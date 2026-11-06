/*
 * Motion interpolation (opt-in: Interpolate=1 in [nedrecomp] of ned.ini).
 *
 * The game moves everything a fixed step per frame and draws once per frame
 * (one dmix!srfDraw), 25 times a second with FrameMs=40. With interpolation
 * on, the srfDraw hook draws extra frames until the next one is due, showing
 * each moving thing part of the way through its step; the game's own frame is
 * drawn last, unchanged. The display runs one game frame behind.
 *
 * What moves (see docs/ANALYSIS.md, "Frame trace"):
 *   - views (scrolling layers): objAdjView, a rectangle of deltas
 *   - objects riding them: objAdjPosition, relative
 *   - characters: objSetPosition, absolute
 * What snaps instead of gliding:
 *   - an object whose animation cel changed this frame (objSetCurrentImage):
 *     its small position change is a per-cel drawing offset, not motion --
 *     except for the part that is its steady travel: an object that moved
 *     the frame before (a surgeon riding the scrolling hallway, 8 px a frame)
 *     still glides by that much, and only the rest of the step snaps
 *   - an object shown or hidden this frame (objSetVisibility)
 *   - a step longer than SNAP_PX: a teleport or wrap-around (the hallway
 *     props jump +1936 px when they wrap)
 *   - an object's first known position
 * Animation cels themselves are never interpolated.
 *
 * The in-between frames move objects with objAdjPosition / objAdjView and
 * undo exactly the same amounts before the game runs again, so the game never
 * sees them.
 */
#define WIN32_LEAN_AND_MEAN
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
#include "native32.h"
#include "fixes.h"

#define SNAP_PX 96
#define SLOTS 4096
#define TOMB 0xFFFFFFFFu

typedef struct {
    uint32_t obj;
    uint32_t tick;          /* the frame the deltas below belong to */
    int32_t x, y;           /* last absolute position (objSetPosition), if known */
    int32_t dx, dy;         /* this frame's movement */
    int32_t v[4];           /* this frame's view deltas */
    uint32_t img;           /* current animation cel */
    int32_t vx, vy;         /* last plain step (no cel change), for cel ticks */
    uint32_t vtick;         /* the frame it was taken in */
    uint8_t known, snap, hard, has_pos, has_view;
    uint8_t vis_now;         /* visibility as last set */
    uint8_t vis_shown;       /* ... and as it was when the last frame was drawn */
    uint8_t vis_seen;        /* vis_shown is valid */
} ient_t;

static ient_t g_tab[SLOTS];
static ient_t* g_movers[SLOTS];
static int g_nmovers;
static uint32_t g_tick = 1;
int g_interp_on;

typedef uint32_t (__stdcall *adjpos_t)(uint32_t, int32_t, int32_t);
typedef uint32_t (__stdcall *adjview_t)(uint32_t, int32_t, int32_t, int32_t, int32_t);
static adjpos_t g_adjpos;
static adjview_t g_adjview;
/* objGetPosition(obj, POINT*), objGetView(obj, RECT*): to check that undoing a
 * nudge really put things back (RDX may clamp a view at its bitmap's edge, and
 * then the same delta the other way overshoots). Buffers are oversized in case
 * RDX writes more than the documented struct. */
typedef uint32_t (__stdcall *getrect_t)(uint32_t, int32_t*);
static getrect_t g_getpos, g_getview;
static int g_drift_logged;
#define UNSET 0x7EEEEEEE   /* buffer filler: tells a filled-in result from none */

/* Read a position (n=2) or view (n=4); 0 if RDX gave nothing back. */
static int get_rect(getrect_t fn, uint32_t obj, int32_t* out, int n) {
    int32_t buf[16];
    for (int i = 0; i < 16; i++) buf[i] = UNSET;
    fn(obj, buf);
    for (int i = 0; i < n; i++) if (buf[i] == UNSET) return 0;
    memcpy(out, buf, n * sizeof *out);
    return 1;
}
static HRESULT (WINAPI *g_dwmflush)(void);

/* Scene changes: the frame counter value at the last create / delete / data
 * change from any thread. In-between frames are only drawn when the scene has
 * been left alone for a couple of frames, so never while a level is being
 * built or torn down. */
static volatile LONG g_struct_tick;
#define SETTLE_TICKS 3

/* For the crash report (fixes.c): what the last in-between frame did. */
static volatile LONG g_in_between;
static DWORD g_main_tid;

static ient_t* slot(uint32_t obj, int create) {
    uint32_t h = (obj >> 4) * 2654435761u;
    ient_t* free_slot = NULL;
    for (int n = 0; n < SLOTS; n++) {
        ient_t* e = &g_tab[(h + n) & (SLOTS - 1)];
        if (e->obj == obj) return e;
        if (e->obj == TOMB && !free_slot) free_slot = e;
        if (!e->obj) {
            if (!create) return NULL;
            e = free_slot ? free_slot : e;
            memset(e, 0, sizeof *e);
            e->obj = obj;
            return e;
        }
    }
    return NULL;
}

static ient_t* touch(uint32_t obj) {
    ient_t* e = slot(obj, 1);
    if (!e) return NULL;
    if (e->tick != g_tick) {
        e->tick = g_tick;
        e->dx = e->dy = 0;
        memset(e->v, 0, sizeof e->v);
        e->snap = e->hard = e->has_pos = e->has_view = 0;
        if (g_nmovers < SLOTS) g_movers[g_nmovers++] = e;
    }
    return e;
}

void interp_set_pos(uint32_t obj, int32_t x, int32_t y) {
    if (!g_interp_on) return;
    ient_t* e = touch(obj);
    if (!e) return;
    if (e->known) { e->dx += x - e->x; e->dy += y - e->y; e->has_pos = 1; }
    else e->hard = 1;
    e->x = x; e->y = y; e->known = 1;
}

void interp_adj_pos(uint32_t obj, int32_t dx, int32_t dy) {
    if (!g_interp_on) return;
    ient_t* e = touch(obj);
    if (!e) return;
    e->dx += dx; e->dy += dy; e->has_pos = 1;
    if (e->known) { e->x += dx; e->y += dy; }
}

void interp_view(uint32_t obj, const int32_t d[4]) {
    if (!g_interp_on) return;
    ient_t* e = touch(obj);
    if (!e) return;
    for (int i = 0; i < 4; i++) e->v[i] += d[i];
    e->has_view = 1;
}

void interp_img(uint32_t obj, uint32_t img) {
    if (!g_interp_on) return;
    ient_t* e = slot(obj, 1);
    if (!e || e->img == img) return;
    e->img = img;
    e = touch(obj);
    if (e) e->snap = 1;
}

/* objSetVisibility: the game sets some objects visible again every frame (the
 * surgeons coming in from the right), so only an actual change snaps. */
void interp_visibility(uint32_t obj, uint32_t visible) {
    if (!g_interp_on) return;
    trace_note("  vis  %08X %u\n", obj, visible);
    ient_t* e = touch(obj);
    if (e) e->vis_now = visible != 0;     /* compared with vis_shown in glide() */
}

int interp_settled(void) { return (LONG)g_tick - g_struct_tick >= SETTLE_TICKS; }

void interp_structural(void) { InterlockedExchange(&g_struct_tick, (LONG)g_tick); }

void interp_forget(uint32_t obj) {        /* deleted: never touch it again */
    interp_structural();
    ient_t* e = slot(obj, 0);
    if (!e) return;
    for (int i = 0; i < g_nmovers; i++)
        if (g_movers[i] == e) g_movers[i] = NULL;
    e->obj = TOMB;
}

/* The part of this frame's step that glides; 0 if none of it does. */
/* Shown or hidden since the last drawn frame? Compared frame to frame, so the
 * game hiding and re-showing an object within one frame does not count. */
static int vis_changed(const ient_t* e) {
    return e->vis_seen && e->vis_now != e->vis_shown;
}

static int glide(const ient_t* e, int32_t* gx, int32_t* gy) {
    if (!e->has_pos || e->hard || vis_changed(e) || (!e->dx && !e->dy)) return 0;
    if (abs(e->dx) > SNAP_PX || abs(e->dy) > SNAP_PX) return 0;
    if (!e->snap) { *gx = e->dx; *gy = e->dy; return 1; }
    /* Cel change: glide by the steady travel of the frame before, if any. */
    if (!e->vtick || g_tick - e->vtick > 2 || (!e->vx && !e->vy)) return 0;
    if (abs(e->dx - e->vx) > SNAP_PX || abs(e->dy - e->vy) > SNAP_PX) return 0;
    *gx = e->vx; *gy = e->vy;
    return 1;
}

static int pos_moves(const ient_t* e) {
    int32_t gx, gy;
    return glide(e, &gx, &gy);
}

static int view_moves(const ient_t* e) {
    if (!e->has_view) return 0;
    for (int i = 0; i < 4; i++) if (abs(e->v[i]) > SNAP_PX) return 0;
    return e->v[0] || e->v[1] || e->v[2] || e->v[3];
}

/* Offsets currently applied, so they can be undone exactly. */
typedef struct { ient_t* e; int32_t px, py, pv[4]; int32_t pos0[2], view0[4]; uint8_t got_pos, got_view; } applied_t;
static applied_t g_applied[SLOTS];
static int g_napplied;

static void apply_back(double frac) {      /* frac of the step not yet shown */
    g_napplied = 0;
    for (int i = 0; i < g_nmovers; i++) {
        ient_t* e = g_movers[i];
        if (!e) continue;
        applied_t a;
        memset(&a, 0, sizeof a);
        a.e = e;
        int any = 0;
        int32_t gx, gy;
        if (glide(e, &gx, &gy) && g_adjpos) {
            a.got_pos = g_getpos && get_rect(g_getpos, e->obj, a.pos0, 2);
            a.px = -(int32_t)lround(gx * frac);
            a.py = -(int32_t)lround(gy * frac);
            if (a.px || a.py) { g_adjpos(e->obj, a.px, a.py); any = 1; }
        }
        if (view_moves(e) && g_adjview) {
            a.got_view = g_getview && get_rect(g_getview, e->obj, a.view0, 4);
            for (int k = 0; k < 4; k++) a.pv[k] = -(int32_t)lround(e->v[k] * frac);
            if (a.pv[0] || a.pv[1] || a.pv[2] || a.pv[3]) {
                g_adjview(e->obj, a.pv[0], a.pv[1], a.pv[2], a.pv[3]);
                any = 1;
            }
        }
        if (any) g_applied[g_napplied++] = a;
    }
}

static void undo(void) {
    for (int i = g_napplied - 1; i >= 0; i--) {
        applied_t* a = &g_applied[i];
        if (a->pv[0] || a->pv[1] || a->pv[2] || a->pv[3])
            g_adjview(a->e->obj, -a->pv[0], -a->pv[1], -a->pv[2], -a->pv[3]);
        if (a->px || a->py)
            g_adjpos(a->e->obj, -a->px, -a->py);
        /* Check it is back where the game left it; if not, put it back. */
        int32_t buf[4];
        if (a->got_view) {
            if (get_rect(g_getview, a->e->obj, buf, 4) && memcmp(buf, a->view0, sizeof a->view0)) {
                if (g_drift_logged++ < 20)
                    fixes_log("[interp] view of %08X off after undo: %d %d %d %d, was %d %d %d %d "
                              "(nudged %+d %+d %+d %+d)\n", a->e->obj, buf[0], buf[1], buf[2], buf[3],
                              a->view0[0], a->view0[1], a->view0[2], a->view0[3],
                              a->pv[0], a->pv[1], a->pv[2], a->pv[3]);
                g_adjview(a->e->obj, a->view0[0] - buf[0], a->view0[1] - buf[1],
                          a->view0[2] - buf[2], a->view0[3] - buf[3]);
            }
        }
        if (a->got_pos) {
            if (get_rect(g_getpos, a->e->obj, buf, 2) && (buf[0] != a->pos0[0] || buf[1] != a->pos0[1])) {
                if (g_drift_logged++ < 20)
                    fixes_log("[interp] position of %08X off after undo: %d,%d, was %d,%d (nudged %+d,%+d)\n",
                              a->e->obj, buf[0], buf[1], a->pos0[0], a->pos0[1], a->px, a->py);
                g_adjpos(a->e->obj, a->pos0[0] - buf[0], a->pos0[1] - buf[1]);
            }
        }
    }
    g_napplied = 0;
}

static LONGLONG qpc(void) { LARGE_INTEGER t; QueryPerformanceCounter(&t); return t.QuadPart; }

/* Called from the srfDraw hook before the game's frame is drawn: draws the
 * in-between frames of the step from the last frame (tick_start) to this one
 * (due), then returns at `due` for the game's own frame. Gives the machine up
 * while it waits, like the plain frame limiter. */
int interp_present(uint32_t (__stdcall *draw)(uint32_t), uint32_t srf,
                   LONGLONG tick_start, LONGLONG due, double qpc_ms) {
    int any = 0, drawn = 0;
    for (int i = 0; i < g_nmovers && !any; i++)
        any = g_movers[i] && (pos_moves(g_movers[i]) || view_moves(g_movers[i]));
    if (!any || due <= tick_start) return 0;
    g_main_tid = GetCurrentThreadId();
    double span = (double)(due - tick_start);
    for (;;) {
        LONGLONG now = qpc();
        double t = (now - tick_start) / span;
        if (t >= 0.97) break;                        /* the game's frame is next */
        if (t > 0) drawn++;
        if (t > 0) {
            rdx_hold();                  /* no loader thread inside RDX meanwhile */
            InterlockedExchange(&g_in_between, 1);
            apply_back(1.0 - t);
            InterlockedExchange(&g_in_between, 2);
            draw(srf);
            InterlockedExchange(&g_in_between, 3);
            undo();
            InterlockedExchange(&g_in_between, 0);
            rdx_release();
        }
        mach_leave();
        LONGLONG before = qpc();
        if (g_dwmflush && g_dwmflush() == S_OK) {
            /* waited for the compositor: one in-between frame per refresh.
             * If it did not actually wait, do not spin. */
            if ((qpc() - before) / qpc_ms < 2.0) Sleep(1);
        } else {
            double left = (due - qpc()) / qpc_ms;
            Sleep(left > 17 ? 16 : left > 2 ? (DWORD)(left - 1) : 0);
        }
        mach_enter();
    }
    return drawn;
}

/* Called from the srfDraw hook after the game's frame: start a new frame's
 * movement record. */
void interp_end_frame(void) {
    /* Remember each object's steady travel for its next cel change. */
    for (int i = 0; i < g_nmovers; i++) {
        ient_t* e = g_movers[i];
        int32_t gx, gy;
        if (!e) continue;
        if (glide(e, &gx, &gy)) { e->vx = gx; e->vy = gy; e->vtick = g_tick; }
        else if (e->has_pos && !e->snap) { e->vx = e->vy = 0; e->vtick = g_tick; }
    }
    /* Visibility as drawn, for the next frame's comparison: every object,
     * not just this frame's movers (one may be hidden without moving). */
    for (int i = 0; i < SLOTS; i++) {
        ient_t* e = &g_tab[i];
        if (e->obj && e->obj != TOMB) { e->vis_shown = e->vis_now; e->vis_seen = 1; }
    }
    g_nmovers = 0;
    if (++g_tick == 0) g_tick = 1;
}

void interp_init(int enabled) {
    g_interp_on = enabled;
    if (!enabled) return;
    HMODULE dmix = GetModuleHandleA("dmix.dll");
    if (!dmix) dmix = LoadLibraryA("dmix.dll");
    g_adjpos = dmix ? (adjpos_t)GetProcAddress(dmix, "_objAdjPosition@12") : NULL;
    g_adjview = dmix ? (adjview_t)GetProcAddress(dmix, "_objAdjView@20") : NULL;
    g_getpos = dmix ? (getrect_t)GetProcAddress(dmix, "_objGetPosition@8") : NULL;
    g_getview = dmix ? (getrect_t)GetProcAddress(dmix, "_objGetView@8") : NULL;
    HMODULE dwm = LoadLibraryA("dwmapi.dll");
    g_dwmflush = dwm ? (HRESULT (WINAPI *)(void))GetProcAddress(dwm, "DwmFlush") : NULL;
    fixes_log("[fix] interpolation on%s\n", g_dwmflush ? " (paced by the compositor)" : "");
}

/* Crash report: where interpolation was, and what it had nudged. */
void interp_report(void) {
    static const char* phase[] = { "not drawing an in-between", "nudging objects",
                                   "drawing an in-between", "undoing the nudges" };
    LONG p = g_in_between;
    fixes_log("[crash] interpolation: %s (thread %lu; in-betweens run on %lu); "
              "frame %u, last scene change %ld; %d mover(s), %d nudged\n",
              phase[p & 3], GetCurrentThreadId(), g_main_tid, g_tick,
              (long)g_struct_tick, g_nmovers, g_napplied);
    for (int i = 0; i < g_napplied && i < 24; i++) {
        applied_t* a = &g_applied[i];
        fixes_log("[crash]   %08X pos %+d,%+d view %+d %+d %+d %+d\n", a->e->obj,
                  a->px, a->py, a->pv[0], a->pv[1], a->pv[2], a->pv[3]);
    }
}

/* For the F9 trace: what interpolation makes of this frame's movers. */
void interp_trace_movers(void) {
    for (int i = 0; i < g_nmovers; i++) {
        ient_t* e = g_movers[i];
        int32_t gx, gy;
        if (!e || !e->has_pos) continue;
        if (glide(e, &gx, &gy))
            trace_note("  glide %08X %+d,%+d%s\n", e->obj, gx, gy, e->snap ? " (cel change: steady part)" : "");
        else
            trace_note("  snap  %08X %+d,%+d (%s)\n", e->obj, e->dx, e->dy,
                       e->hard ? "first position" :
                       vis_changed(e) ? "shown/hidden" :
                       (abs(e->dx) > SNAP_PX || abs(e->dy) > SNAP_PX) ? "jump" :
                       e->snap ? "cel change, no steady travel" : "no movement");
    }
}
