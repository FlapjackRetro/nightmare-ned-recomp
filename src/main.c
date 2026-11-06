/*
 * nedrecomp: the native32 host for Nightmare Ned's lifted NITENED.EXE.
 *
 * Put nedrecomp.exe in the game folder, next to the retail NITENED.EXE (built
 * by tools/ned_install.py). It maps NITENED.EXE at its own base (0x00400000),
 * binds its imports -- the real Windows, DirectX, Intel RDX and Smacker DLLs,
 * except the ones src/fixes.c replaces -- and runs the lifted CRT entry point.
 */
#define WIN32_LEAN_AND_MEAN
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include "native32.h"
#include "fixes.h"

#define NED_BASE  0x00400000u
#define NED_ENTRY 0x0048D210u   /* WinMainCRTStartup */

/* Overrides are done by renaming lifted bodies (tools/run_lift.py), so
 * nothing is looked up by hand. */
recomp_func_t recomp_lookup_manual(uint32_t va) { (void)va; return NULL; }

/* Watchdog: every 2 s, log which lifted function the machine is in and how
 * many indirect calls (every import call is one) happened since the last
 * tick. If the same function is still running with no calls, the game is
 * stuck in it; dump the most recent indirect calls by name once. Reading
 * these globals without the machine lock is racy but only for display.
 * Off unless NED_WATCHDOG=1: it is for finding hangs, and fills the log. */
static DWORD WINAPI watchdog(LPVOID unused) {
    (void)unused;
    uint32_t last_calls = g_icall_count, last_func = 0;
    int stuck = 0;
    for (;;) {
        Sleep(2000);
        uint32_t calls = g_icall_count, func = g_cur_func, delta = calls - last_calls;
        const char* nm = native32_name(func);
        fixes_log("[watchdog] in 0x%08X%s%s, %u calls in 2 s\n", func,
                  nm ? " " : "", nm ? nm : "", delta);
        /* What the recent indirect calls (imports, mostly) went to: the
         * busiest few of the last ICALL_TRACE_SIZE, by name. */
        if (delta > 100000) {
            uint32_t tgt[ICALL_TRACE_SIZE];
            int cnt[ICALL_TRACE_SIZE], n = 0;
            for (int i = 0; i < ICALL_TRACE_SIZE; i++) {
                uint32_t v = g_icall_trace[i];
                int k = 0;
                while (k < n && tgt[k] != v) k++;
                if (k == n) { tgt[n] = v; cnt[n++] = 0; }
                cnt[k]++;
            }
            for (int r = 0; r < 4 && r < n; r++) {
                int best = r;
                for (int k = r + 1; k < n; k++) if (cnt[k] > cnt[best]) best = k;
                uint32_t tv = tgt[best]; int tc = cnt[best];
                tgt[best] = tgt[r]; cnt[best] = cnt[r]; tgt[r] = tv; cnt[r] = tc;
                const char* tn = native32_name(tv);
                fixes_log("    %3d/%d  0x%08X %s\n", tc, ICALL_TRACE_SIZE, tv, tn ? tn : "");
            }
        }
        stuck = (func == last_func && delta < 4) ? stuck + 1 : 0;
        if (stuck == 2) {
            fixes_log("[watchdog] no progress for 4 s; last indirect calls:\n");
            for (int i = 1; i <= 24 && i <= (int)g_icall_trace_idx; i++) {
                uint32_t k = (g_icall_trace_idx - i) & (ICALL_TRACE_SIZE - 1);
                const char* n = native32_name(g_icall_trace[k]);
                fixes_log("    0x%08X  from 0x%08X  %s\n", g_icall_trace[k], g_icall_from[k],
                          n ? n : "");
            }
        }
        last_calls = calls;
        last_func = func;
    }
}

static DWORD WINAPI guest_main(LPVOID unused) {
    (void)unused;
    native32_call_guest(NED_ENTRY, 0, NULL);   /* the CRT ends in ExitProcess */
    return 0;
}

int main(void) {
    char dir[MAX_PATH], exe[MAX_PATH];
    GetModuleFileNameA(NULL, dir, MAX_PATH);
    char* slash = strrchr(dir, '\\');
    if (slash) slash[1] = 0;
    _snprintf(exe, MAX_PATH, "%sNITENED.EXE", dir);
    exe[MAX_PATH - 1] = 0;
    if (GetFileAttributesA(exe) == INVALID_FILE_ATTRIBUTES) {
        fprintf(stderr, "nedrecomp: %s not found.\n"
                        "Put nedrecomp.exe in the Nightmare Ned game folder.\n", exe);
        return 1;
    }

    /* Keep 0x00400000 free before anything else lands there: the launching
     * process re-starts itself with the range reserved and exits with the
     * child's exit code, so only the child gets past this line. */
    native32_hold_image(exe, NED_BASE);

    SetCurrentDirectoryA(dir);
    SetDllDirectoryA(dir);             /* dmix.dll, Dino2d.dll, SMACKW32.DLL */
    native32_init();
    fixes_init(dir);

    if (!native32_map(exe, NED_BASE)) {
        fixes_log("nedrecomp: cannot map %s at 0x%08X\n", exe, NED_BASE);
        return 2;
    }
    /* One shim array for the whole bind: the fixes, then the trace hooks,
     * then (interpolating only) a pass-through for every other RDX import.
     * The first entry with a name wins. */
    int nrdx = fixes_serial_wanted() ? g_nrdx_shims : 0;
    int nall = g_nshims + g_ntrace_shims + nrdx;
    native32_shim_t* shims = (native32_shim_t*)calloc(nall, sizeof *shims);
    memcpy(shims, g_shims, g_nshims * sizeof *shims);
    memcpy(shims + g_nshims, g_trace_shims, g_ntrace_shims * sizeof *shims);
    memcpy(shims + g_nshims + g_ntrace_shims, g_rdx_shims, nrdx * sizeof *shims);
    int unresolved = native32_bind(NED_BASE, shims, nall);
    rdx_serial_report(nrdx);
    if (unresolved)
        fixes_log("nedrecomp: %d import(s) unresolved (see [bind] lines above)\n", unresolved);
    fixes_patch_rdx();

    /* Lifted frames are much bigger than the originals: run on a large stack
     * (the host's own /STACK is small, see native32_hold_image). */
    HANDLE t = CreateThread(NULL, 64u << 20, guest_main, NULL,
                            STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);
    if (!t) {
        fixes_log("nedrecomp: CreateThread failed (%lu)\n", GetLastError());
        return 3;
    }
    const char* wd = getenv("NED_WATCHDOG");
    if (wd && !strcmp(wd, "1"))
        CloseHandle(CreateThread(NULL, 0, watchdog, NULL, 0, NULL));
    WaitForSingleObject(t, INFINITE);
    DWORD code = 0;
    GetExitCodeThread(t, &code);
    return (int)code;
}
