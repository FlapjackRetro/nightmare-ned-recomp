/*
 * Serializing the game's calls into Intel RDX (dmix.dll, Dino2d.dll).
 *
 * native32 lets go of the machine lock for every native call, so the game's
 * background loader can be inside RDX while the main thread is too. The
 * original game never drew while a load was running in RDX, so that never
 * mattered. Interpolation's in-between frames do draw then, and RDX is not
 * thread-safe: the result was a crash in RDXP5.DLL during a level load.
 *
 * So with Interpolate=1, every RDX call holds one RDX lock:
 *   - the game's imports go through the pass-through thunks below (bound by
 *     name after the explicit shims, which win, and use RDX_CALL themselves);
 *   - interpolation holds it for each whole in-between frame (rdx_hold).
 * The rule that keeps this free of deadlocks: nobody waits for the RDX lock
 * while holding the machine lock. RDX may call back into the game (render
 * callbacks), which takes the machine lock while the RDX lock is held, so
 * the order is always RDX lock, then machine lock.
 *
 * With Interpolate=0 (the default) none of this is bound or taken: the game
 * calls RDX exactly as it does without the recomp's extras.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <string.h>
#include "native32.h"
#include "fixes.h"

#include "rdx_imports.inc"
#define N_RDX ((int)(sizeof g_rdx_imports / sizeof g_rdx_imports[0]))

#ifdef _MSC_VER
#define THREAD_LOCAL __declspec(thread)
#else
#define THREAD_LOCAL __thread
#endif

static CRITICAL_SECTION g_rdx;
static THREAD_LOCAL const char* t_last;      /* for the crash report */
const char* rdx_last_call(void) { return t_last ? t_last : "(none)"; }
void rdx_note(const char* name) { t_last = name; }
static int g_rdx_on;

void rdx_serial_init(int on) {
    InitializeCriticalSection(&g_rdx);
    g_rdx_on = on;
}

void rdx_serial_report(int bound) {
    if (g_rdx_on) fixes_log("[fix] RDX calls serialized (%d pass-throughs)\n", bound);
}

/* Around a native RDX call made from a shim (RDX_CALL): the machine goes to
 * the other guest threads, as it would through native32's own bridge. */
void rdx_begin(void) {
    if (!g_rdx_on) return;
    mach_leave();
    EnterCriticalSection(&g_rdx);
}
uint32_t rdx_end_ret(uint32_t v) {
    if (g_rdx_on) {
        LeaveCriticalSection(&g_rdx);
        mach_enter();
    }
    return v;
}

/* For a block that runs host code against RDX and guest-visible state (an
 * in-between frame): both locks, taken in the safe order. */
void rdx_hold(void) {
    if (!g_rdx_on) return;
    mach_leave();
    EnterCriticalSection(&g_rdx);
    mach_enter();
}
void rdx_release(void) {
    if (g_rdx_on) LeaveCriticalSection(&g_rdx);
}

typedef uint32_t u32;
typedef u32 (__stdcall *f0)(void);
typedef u32 (__stdcall *f1)(u32);
typedef u32 (__stdcall *f2)(u32, u32);
typedef u32 (__stdcall *f3)(u32, u32, u32);
typedef u32 (__stdcall *f4)(u32, u32, u32, u32);
typedef u32 (__stdcall *f5)(u32, u32, u32, u32, u32);
typedef u32 (__stdcall *f6)(u32, u32, u32, u32, u32, u32);
typedef u32 (__stdcall *f7)(u32, u32, u32, u32, u32, u32, u32);

static FARPROC g_rdx_fn[N_RDX];
static signed char g_rdx_struct[N_RDX];      /* 0 unknown, 1 changes the scene, -1 not */

/* Calls that build, tear down or refill the scene, as opposed to moving or
 * drawing what is there. */
static int changes_scene(const char* name) {
    /* Only what builds or tears down: per-frame calls such as hseqSetData,
     * objApplyEffect or fxSetActive (made while a surgeon slides in) must not
     * count, or interpolation is off whenever they run. */
    static const char* words[] = { "Create", "Delete", "SetPointer",
        "SetCompressedImage", "AddObject", "SetDestWindow" };
    for (int i = 0; i < (int)(sizeof words / sizeof words[0]); i++)
        if (strstr(name, words[i])) return 1;
    return -1;
}

static u32 call_n(FARPROC p, int argc, const u32* a) {
    switch (argc) {
    case 0: return ((f0)p)();
    case 1: return ((f1)p)(a[0]);
    case 2: return ((f2)p)(a[0], a[1]);
    case 3: return ((f3)p)(a[0], a[1], a[2]);
    case 4: return ((f4)p)(a[0], a[1], a[2], a[3]);
    case 5: return ((f5)p)(a[0], a[1], a[2], a[3], a[4]);
    case 6: return ((f6)p)(a[0], a[1], a[2], a[3], a[4], a[5]);
    default: return ((f7)p)(a[0], a[1], a[2], a[3], a[4], a[5], a[6]);
    }
}

static void rdx_forward(int i) {
    int argc = g_rdx_imports[i].argc;
    if (!g_rdx_fn[i]) {
        HMODULE h = LoadLibraryA(g_rdx_imports[i].dll);
        g_rdx_fn[i] = h ? GetProcAddress(h, g_rdx_imports[i].name) : NULL;
    }
    if (!g_rdx_struct[i]) g_rdx_struct[i] = (signed char)changes_scene(g_rdx_imports[i].name);
    if (g_rdx_struct[i] > 0) interp_structural();
    trace_note("  rdx  %s%s\n", g_rdx_imports[i].name, g_rdx_struct[i] > 0 ? " (scene change)" : "");
    t_last = g_rdx_imports[i].name;
    u32 a[7];
    const u32* sp = (const u32*)(uintptr_t)(g_esp + 4);   /* read before letting go */
    for (int k = 0; k < argc; k++) a[k] = sp[k];
    if (!g_rdx_fn[i]) {
        fixes_log("[rdx] %s!%s missing\n", g_rdx_imports[i].dll, g_rdx_imports[i].name);
        g_eax = 0xFFFFFFFFu;
    } else {
        g_eax = RDX_CALL(call_n(g_rdx_fn[i], argc, a));
    }
    g_esp += 4 + 4 * argc;                                  /* ret n (stdcall) */
}

#define T(i) static void rdx_thunk_##i(void) { rdx_forward(i); }
T(0)
T(1)
T(2)
T(3)
T(4)
T(5)
T(6)
T(7)
T(8)
T(9)
T(10)
T(11)
T(12)
T(13)
T(14)
T(15)
T(16)
T(17)
T(18)
T(19)
T(20)
T(21)
T(22)
T(23)
T(24)
T(25)
T(26)
T(27)
T(28)
T(29)
T(30)
T(31)
T(32)
T(33)
T(34)
T(35)
T(36)
T(37)
T(38)
T(39)
T(40)
T(41)
T(42)
T(43)
T(44)
T(45)
T(46)
T(47)
#undef T

native32_shim_t g_rdx_shims[] = {
    { "_bkgCreate@4", rdx_thunk_0 },
    { "_bkgDelete@4", rdx_thunk_1 },
    { "_bkgSetData@8", rdx_thunk_2 },
    { "_bkgSetFlags@8", rdx_thunk_3 },
    { "_grdCreateEx@24", rdx_thunk_4 },
    { "_grdSetData@12", rdx_thunk_5 },
    { "_hbmpCreate@16", rdx_thunk_6 },
    { "_hbmpDelete@4", rdx_thunk_7 },
    { "_hbmpGetLockedBuffer@12", rdx_thunk_8 },
    { "_hbmpReleaseBuffer@4", rdx_thunk_9 },
    { "_hbmpSetCompressedImage@12", rdx_thunk_10 },
    { "_hbmpSetPointer@12", rdx_thunk_11 },
    { "_hbmpSetTransparencyColor@8", rdx_thunk_12 },
    { "_hseqCreate@20", rdx_thunk_13 },
    { "_hseqDelete@4", rdx_thunk_14 },
    { "_hseqGetData@12", rdx_thunk_15 },
    { "_hseqSetData@12", rdx_thunk_16 },
    { "_sprCreate@4", rdx_thunk_17 },
    { "_sprDelete@4", rdx_thunk_18 },
    { "_sprSetData@8", rdx_thunk_19 },
    { "_tleCreate@4", rdx_thunk_20 },
    { "_tleSetData@8", rdx_thunk_21 },
    { "_fxGetActive@8", rdx_thunk_22 },
    { "_fxSetActive@8", rdx_thunk_23 },
    { "_grpAddObject@8", rdx_thunk_24 },
    { "_grpCreate@4", rdx_thunk_25 },
    { "_grpDelete@4", rdx_thunk_26 },
    { "_objAdjPosition@12", rdx_thunk_27 },
    { "_objAdjView@20", rdx_thunk_28 },
    { "_objApplyEffect@28", rdx_thunk_29 },
    { "_objGetDrawOrder@8", rdx_thunk_30 },
    { "_objGetPosition@8", rdx_thunk_31 },
    { "_objGetView@8", rdx_thunk_32 },
    { "_objGetVisibility@8", rdx_thunk_33 },
    { "_objPrepare@4", rdx_thunk_34 },
    { "_objRemoveEffect@8", rdx_thunk_35 },
    { "_objSetCurrentImage@8", rdx_thunk_36 },
    { "_objSetDestRect@20", rdx_thunk_37 },
    { "_objSetDestination@8", rdx_thunk_38 },
    { "_objSetDrawOrder@8", rdx_thunk_39 },
    { "_objSetPosition@12", rdx_thunk_40 },
    { "_objSetVisibility@8", rdx_thunk_41 },
    { "_srfClearColor@4", rdx_thunk_42 },
    { "_srfCreate@16", rdx_thunk_43 },
    { "_srfDelete@4", rdx_thunk_44 },
    { "_srfDraw@4", rdx_thunk_45 },
    { "_srfSetColor@8", rdx_thunk_46 },
    { "_srfSetDestWindow@8", rdx_thunk_47 },
};
const int g_nrdx_shims = (int)(sizeof g_rdx_shims / sizeof g_rdx_shims[0]);

typedef char rdx_count_matches[(sizeof g_rdx_shims / sizeof g_rdx_shims[0]) == N_RDX ? 1 : -1];
