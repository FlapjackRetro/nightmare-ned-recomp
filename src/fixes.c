/*
 * Fixes for running Nightmare Ned's lifted code on modern Windows.
 * Each one is explained, with addresses, in docs/ANALYSIS.md and docs/PLAN.md.
 *
 * Two kinds of fix live here:
 *   - import shims (native32_shim_t): replace an imported function by name;
 *     they run in the lifted model -- arguments at g_esp + 4, result in g_eax,
 *     and the shim pops what the callee would (stdcall).
 *   - overrides: a hand-written sub_XXXXXXXX replacing the lifted function of
 *     that VA (listed in src/overrides.txt; the lift is kept as *_lifted).
 */
#define WIN32_LEAN_AND_MEAN
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include "native32.h"
#include "fixes.h"

#define ARG(i) (((const uint32_t*)(uintptr_t)(g_esp + 4))[i])
#define POP_STDCALL(n) (g_esp += 4 + 4 * (n))

static char g_gamedir[MAX_PATH];   /* with a trailing backslash */
static FILE* g_log;

void fixes_log(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    if (g_log) {
        va_start(ap, fmt);
        vfprintf(g_log, fmt, ap);
        va_end(ap);
        fflush(g_log);
    }
}

/* --------------------------------------------------------------------
 * Fix 1: ned.ini lives in the game folder.
 *
 * The game passes the bare name "ned.ini" to the *PrivateProfile* APIs, which
 * Windows resolves to the Windows folder (C:\Windows\ned.ini). Resolve any
 * bare INI name against the game folder instead.
 * -------------------------------------------------------------------- */
static const char* ini_path(uint32_t va, char* buf) {
    const char* name = (const char*)(uintptr_t)va;
    if (!name || strpbrk(name, "\\/:")) return name;
    _snprintf(buf, MAX_PATH, "%s%s", g_gamedir, name);
    buf[MAX_PATH - 1] = 0;
    return buf;
}

static void shim_GetPrivateProfileStringA(void) {
    char path[MAX_PATH];
    g_eax = GetPrivateProfileStringA((LPCSTR)(uintptr_t)ARG(0), (LPCSTR)(uintptr_t)ARG(1),
                                     (LPCSTR)(uintptr_t)ARG(2), (LPSTR)(uintptr_t)ARG(3),
                                     ARG(4), ini_path(ARG(5), path));
    POP_STDCALL(6);
}

static void shim_GetPrivateProfileIntA(void) {
    char path[MAX_PATH];
    g_eax = GetPrivateProfileIntA((LPCSTR)(uintptr_t)ARG(0), (LPCSTR)(uintptr_t)ARG(1),
                                  (INT)ARG(2), ini_path(ARG(3), path));
    POP_STDCALL(4);
}

static void shim_WritePrivateProfileStringA(void) {
    char path[MAX_PATH];
    g_eax = WritePrivateProfileStringA((LPCSTR)(uintptr_t)ARG(0), (LPCSTR)(uintptr_t)ARG(1),
                                       (LPCSTR)(uintptr_t)ARG(2), ini_path(ARG(3), path));
    POP_STDCALL(4);
}

/* --------------------------------------------------------------------
 * Fix 4: null-guard the RDX object calls the level code makes with the
 * result of a failed background load (crash at dmix.dll+0x8D09 in
 * objSetDestination). A null object is skipped with an error result and
 * logged once per function, instead of crashing inside the DLL.
 * -------------------------------------------------------------------- */
typedef uint32_t (__stdcall *fn2_t)(uint32_t, uint32_t);

typedef struct {
    const char* dll;
    const char* name;
    fn2_t real;
    int reported;
} guard2_t;

static guard2_t g_guard[] = {
    { "dmix.dll",   "_objSetDestination@8", NULL, 0 },
    { "dmix.dll",   "_objSetVisibility@8",  NULL, 0 },
    { "dmix.dll",   "_objSetDrawOrder@8",   NULL, 0 },
    { "Dino2d.dll", "_hbmpSetTransparencyColor@8", NULL, 0 },
};

static void guarded2(guard2_t* g) {
    uint32_t obj = ARG(0), arg = ARG(1);
    if (!g->real) {
        HMODULE h = LoadLibraryA(g->dll);
        g->real = h ? (fn2_t)GetProcAddress(h, g->name) : NULL;
    }
    if (!obj || !g->real) {
        if (!g->reported++)
            fixes_log("[fix] %s!%s called with a null object from 0x%08X; skipped "
                      "(further calls not logged)\n", g->dll, g->name, g_cur_func);
        g_eax = 0xFFFFFFFFu;
    } else {
        g_eax = g->real(obj, arg);
    }
    POP_STDCALL(2);
}

static void shim_objSetDestination(void)  { guarded2(&g_guard[0]); }
static void shim_objSetVisibility(void)   { guarded2(&g_guard[1]); }
static void shim_objSetDrawOrder(void)    { guarded2(&g_guard[2]); }
static void shim_hbmpSetTransparency(void) { guarded2(&g_guard[3]); }

/* --------------------------------------------------------------------
 * Fix 5: the background-load wait (0x459170).
 *
 *     wait(request):  loop { if (flags & 0x0C) return 5;   -- failed
 *                            if (flags & 0x10) return 0; } -- done
 *
 * The lifted original spins without a native call, so under native32's
 * machine lock the loader thread it waits for can never run. Wait properly:
 * give the machine up and sleep between checks. A failed load is logged with
 * the request's type and arguments, which is what we need to chase the
 * level-load crash (docs/ANALYSIS.md, "The level-load crash").
 * -------------------------------------------------------------------- */
void sub_00459170(void) {
    uint32_t req = MEM32(g_esp + 4);
    uint32_t caller = g_cur_func;
    for (unsigned n = 0;; n++) {
        uint8_t flags = MEM8(req);
        if (flags & 0x0C) {
            fixes_log("[fix] background load failed: request 0x%08X flags %02X type %u "
                      "args %08X %08X (waited from 0x%08X)\n", req, flags,
                      MEM32(req + 0x10), MEM32(req + 0x4), MEM32(req + 0x8), caller);
            SET_LO16(g_eax, 5);
            break;
        }
        if (flags & 0x10) {
            SET_LO16(g_eax, 0);
            break;
        }
        mach_leave();                  /* let the loader thread have the machine */
        Sleep(n < 16 ? 0 : 1);
        mach_enter();
    }
    g_esp += 4;                        /* ret (cdecl: the caller pops the argument) */
}

/* -------------------------------------------------------------------- */

native32_shim_t g_shims[] = {
    { "GetPrivateProfileStringA",   shim_GetPrivateProfileStringA },
    { "GetPrivateProfileIntA",      shim_GetPrivateProfileIntA },
    { "WritePrivateProfileStringA", shim_WritePrivateProfileStringA },
    { "_objSetDestination@8",       shim_objSetDestination },
    { "_objSetVisibility@8",        shim_objSetVisibility },
    { "_objSetDrawOrder@8",         shim_objSetDrawOrder },
    { "_hbmpSetTransparencyColor@8", shim_hbmpSetTransparency },
};
const int g_nshims = (int)(sizeof g_shims / sizeof g_shims[0]);

void fixes_init(const char* gamedir) {
    char path[MAX_PATH];
    lstrcpynA(g_gamedir, gamedir, MAX_PATH);
    _snprintf(path, MAX_PATH, "%snedrecomp.log", g_gamedir);
    path[MAX_PATH - 1] = 0;
    g_log = fopen(path, "w");
}
