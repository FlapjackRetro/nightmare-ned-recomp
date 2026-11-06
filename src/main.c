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
    int unresolved = native32_bind(NED_BASE, g_shims, g_nshims);
    if (unresolved)
        fixes_log("nedrecomp: %d import(s) unresolved (see [bind] lines above)\n", unresolved);

    /* Lifted frames are much bigger than the originals: run on a large stack
     * (the host's own /STACK is small, see native32_hold_image). */
    HANDLE t = CreateThread(NULL, 64u << 20, guest_main, NULL,
                            STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);
    if (!t) {
        fixes_log("nedrecomp: CreateThread failed (%lu)\n", GetLastError());
        return 3;
    }
    WaitForSingleObject(t, INFINITE);
    DWORD code = 0;
    GetExitCodeThread(t, &code);
    return (int)code;
}
