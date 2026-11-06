/*
 * Frame trace: what moves, and what reads the clock, frame by frame.
 *
 * F9 starts and stops it. While on, each frame (one dmix!srfDraw) writes to
 * nedtrace.log in the game folder its lines, then a line closing it:
 *
 *   F <n> +<ms>                       frame number, ms since the previous one
 *
 * The lines above an F line belong to that frame:
 *
 *     clock <caller> x<count>         a lifted function read the game clock
 *                                     (0x445ED0, ms from QueryPerformanceCounter)
 *     pos <obj> <x>,<y> (<dx>,<dy>)   objSetPosition / objAdjPosition
 *     img <obj> <image>               objSetCurrentImage, when it changed
 *     view <obj> <a> <b> <c> <d>      objAdjView (a rectangle, by value)
 *     dest <obj> <l> <t> <r> <b>      objSetDestRect
 *
 * Clock-driven code shows up as "clock" lines; frame-driven motion as
 * pos/view steps of the same size every frame. It is the groundwork for
 * interpolation too: everything that moves on screen, and how.
 */
#define WIN32_LEAN_AND_MEAN
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include "native32.h"
#include "fixes.h"

#define ARG(i) (((const uint32_t*)(uintptr_t)(g_esp + 4))[i])
#define POP_STDCALL(n) (g_esp += 4 + 4 * (n))

static FILE* g_trace;
static char g_trace_path[MAX_PATH];
static uint32_t g_frame;
static LONGLONG g_last_qpc;
static double g_qpc_ms;
static int g_f9_down;

/* --- the game clock: who reads it ------------------------------------ */
#define MAX_CLOCK 64
static uint32_t g_clk_caller[MAX_CLOCK], g_clk_count[MAX_CLOCK];
static int g_clk_n;

void sub_00445ED0_lifted(void);
void sub_00445ED0(void) {
    uint32_t caller = g_cur_func;     /* RECOMP_CALL leaves the caller's VA here */
    sub_00445ED0_lifted();            /* tail call: it pops our return address */
    if (!g_trace) return;
    int i = 0;
    while (i < g_clk_n && g_clk_caller[i] != caller) i++;
    if (i == g_clk_n && g_clk_n < MAX_CLOCK) { g_clk_caller[i] = caller; g_clk_count[i] = 0; g_clk_n++; }
    if (i < g_clk_n) g_clk_count[i]++;
}

/* --- object state, to report changes and deltas ---------------------- */
typedef struct { uint32_t obj; int32_t x, y; uint32_t img; int seen; } objstate_t;
#define OBJ_SLOTS 2048
static objstate_t g_obj[OBJ_SLOTS];

static objstate_t* obj_slot(uint32_t obj) {
    uint32_t h = (obj >> 4) * 2654435761u;
    for (int n = 0; n < OBJ_SLOTS; n++) {
        objstate_t* s = &g_obj[(h + n) & (OBJ_SLOTS - 1)];
        if (s->obj == obj || !s->obj) { s->obj = obj; return s; }
    }
    return &g_obj[0];
}

static FARPROC dmix_fn(const char* name) {
    HMODULE h = GetModuleHandleA("dmix.dll");
    return h ? GetProcAddress(h, name) : NULL;
}

typedef uint32_t (__stdcall *f2_t)(uint32_t, uint32_t);
typedef uint32_t (__stdcall *f3_t)(uint32_t, uint32_t, uint32_t);
typedef uint32_t (__stdcall *f5_t)(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);

static void shim_objSetPosition(void) {
    static f3_t real;
    if (!real) real = (f3_t)dmix_fn("_objSetPosition@12");
    uint32_t obj = ARG(0), x = ARG(1), y = ARG(2);
    interp_set_pos(obj, (int32_t)x, (int32_t)y);
    if (g_trace) {
        objstate_t* s = obj_slot(obj);
        fprintf(g_trace, "  pos  %08X %d,%d (%+d,%+d)\n", obj, (int32_t)x, (int32_t)y,
                s->seen ? (int32_t)x - s->x : 0, s->seen ? (int32_t)y - s->y : 0);
        s->x = (int32_t)x; s->y = (int32_t)y; s->seen = 1;
    }
    g_eax = real ? RDX_CALL(real(obj, x, y)) : 0xFFFFFFFFu;
    POP_STDCALL(3);
}

static void shim_objAdjPosition(void) {
    static f3_t real;
    if (!real) real = (f3_t)dmix_fn("_objAdjPosition@12");
    uint32_t obj = ARG(0), dx = ARG(1), dy = ARG(2);
    interp_adj_pos(obj, (int32_t)dx, (int32_t)dy);
    if (g_trace) {
        objstate_t* s = obj_slot(obj);
        s->x += (int32_t)dx; s->y += (int32_t)dy;
        fprintf(g_trace, "  adj  %08X (%+d,%+d)%s\n", obj, (int32_t)dx, (int32_t)dy,
                s->seen ? "" : " [start unknown]");
    }
    g_eax = real ? RDX_CALL(real(obj, dx, dy)) : 0xFFFFFFFFu;
    POP_STDCALL(3);
}

static void shim_objSetCurrentImage(void) {
    static f2_t real;
    if (!real) real = (f2_t)dmix_fn("_objSetCurrentImage@8");
    uint32_t obj = ARG(0), img = ARG(1);
    interp_img(obj, img);
    if (g_trace) {
        objstate_t* s = obj_slot(obj);
        if (s->img != img) fprintf(g_trace, "  img  %08X %08X\n", obj, img);
        s->img = img;
    }
    g_eax = real ? RDX_CALL(real(obj, img)) : 0xFFFFFFFFu;
    POP_STDCALL(2);
}

static void shim_objAdjView(void) {
    static f5_t real;
    if (!real) real = (f5_t)dmix_fn("_objAdjView@20");
    uint32_t a[5];
    for (int i = 0; i < 5; i++) a[i] = ARG(i);
    interp_view(a[0], (const int32_t*)&a[1]);
    if (g_trace)
        fprintf(g_trace, "  view %08X %d %d %d %d\n", a[0], (int32_t)a[1], (int32_t)a[2],
                (int32_t)a[3], (int32_t)a[4]);
    g_eax = real ? RDX_CALL(real(a[0], a[1], a[2], a[3], a[4])) : 0xFFFFFFFFu;
    POP_STDCALL(5);
}

static void shim_objSetDestRect(void) {
    static f5_t real;
    if (!real) real = (f5_t)dmix_fn("_objSetDestRect@20");
    uint32_t a[5];
    for (int i = 0; i < 5; i++) a[i] = ARG(i);
    if (g_trace)
        fprintf(g_trace, "  dest %08X %d %d %d %d\n", a[0], (int32_t)a[1], (int32_t)a[2],
                (int32_t)a[3], (int32_t)a[4]);
    g_eax = real ? RDX_CALL(real(a[0], a[1], a[2], a[3], a[4])) : 0xFFFFFFFFu;
    POP_STDCALL(5);
}

/* Extra lines for the trace from other files (RDX calls, interpolation). */
void trace_note(const char* fmt, ...) {
    if (!g_trace) return;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(g_trace, fmt, ap);
    va_end(ap);
}

/* --- per frame: called from the srfDraw shim -------------------------- */
void trace_frame(void) {
    int down = (GetAsyncKeyState(VK_F9) & 0x8000) != 0;
    if (down && !g_f9_down) {
        if (g_trace) {
            fprintf(g_trace, "# trace stopped after %u frames\n", g_frame);
            fclose(g_trace);
            g_trace = NULL;
            fixes_log("[trace] stopped (%u frames) -> %s\n", g_frame, g_trace_path);
        } else if ((g_trace = fopen(g_trace_path, "a")) != NULL) {
            g_frame = 0;
            g_clk_n = 0;
            memset(g_obj, 0, sizeof g_obj);
            fprintf(g_trace, "# trace started\n");
            fixes_log("[trace] started -> %s\n", g_trace_path);
        }
    }
    g_f9_down = down;
    if (!g_trace) return;

    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    for (int i = 0; i < g_clk_n; i++)
        fprintf(g_trace, "  clock %08X x%u\n", g_clk_caller[i], g_clk_count[i]);
    g_clk_n = 0;
    fprintf(g_trace, "F %u +%.1f\n", ++g_frame,
            g_last_qpc ? (t.QuadPart - g_last_qpc) / g_qpc_ms : 0.0);
    g_last_qpc = t.QuadPart;
}

/* Deleting an object: forget it, so interpolation never moves a freed one.
 * Each delete must be looked up in the DLL that exports it: sprDelete and
 * bkgDelete are Dino2d's, not dmix's. (Looked up in dmix they were never
 * found, so the game's backgrounds and sprites were never deleted: the next
 * level drew the old ones from freed memory -- garbage, then RDXP5 crashes.) */
typedef uint32_t (__stdcall *f1_t)(uint32_t);
#define DELETE_SHIM(fn, dll, name)                              \
    static void fn(void) {                                      \
        static f1_t real;                                       \
        if (!real) {                                            \
            HMODULE h_ = LoadLibraryA(dll);                     \
            real = h_ ? (f1_t)GetProcAddress(h_, name) : NULL;  \
            if (!real) fixes_log("[trace] %s!%s not found\n", dll, name); \
        }                                                       \
        uint32_t obj = ARG(0);                                  \
        interp_forget(obj);                                     \
        g_eax = real ? RDX_CALL(real(obj)) : 0xFFFFFFFFu;       \
        POP_STDCALL(1);                                         \
    }
DELETE_SHIM(shim_sprDelete, "Dino2d.dll", "_sprDelete@4")
DELETE_SHIM(shim_bkgDelete, "Dino2d.dll", "_bkgDelete@4")
DELETE_SHIM(shim_grpDelete, "dmix.dll",   "_grpDelete@4")

native32_shim_t g_trace_shims[] = {
    { "_sprDelete@4",          shim_sprDelete },
    { "_bkgDelete@4",          shim_bkgDelete },
    { "_grpDelete@4",          shim_grpDelete },
    { "_objSetPosition@12",    shim_objSetPosition },
    { "_objAdjPosition@12",    shim_objAdjPosition },
    { "_objSetCurrentImage@8", shim_objSetCurrentImage },
    { "_objAdjView@20",        shim_objAdjView },
    { "_objSetDestRect@20",    shim_objSetDestRect },
};
const int g_ntrace_shims = (int)(sizeof g_trace_shims / sizeof g_trace_shims[0]);

void trace_init(const char* gamedir) {
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    g_qpc_ms = f.QuadPart / 1000.0;
    _snprintf(g_trace_path, MAX_PATH, "%snedtrace.log", gamedir);
    g_trace_path[MAX_PATH - 1] = 0;
}
