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
#include <mmsystem.h>   /* timeBeginPeriod (winmm) */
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
 * Fix 6: frame pacing.
 *
 * Every frame ends in one dmix!srfDraw (the composite to the window). The
 * game's scripted sequences pace themselves: draw, then Sleep until 83 ms
 * (0x53) have passed since the frame began (0x433F07, 0x4340C6, 0x434250) --
 * 12 frames a second. The gameplay loop (0x419FF0) has no such wait: its
 * animation and camera move a fixed step per frame, so on modern hardware
 * they ran many times too fast. Hold each srfDraw to at least FrameMs after
 * the previous one. The game's own waits measure from before the draw, so
 * where it already paces itself this adds nothing.
 *
 * FrameMs comes from [nedrecomp] in ned.ini (default 83; 0 turns it off).
 * The wait gives the machine up, so the loader and sound threads run.
 * -------------------------------------------------------------------- */
typedef uint32_t (__stdcall *fn1_t)(uint32_t);
static fn1_t g_srfDraw;
static double g_frame_ms = 83.0, g_qpc_ms;
static LONGLONG g_next_frame;

static LONGLONG qpc_now(void) {
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return t.QuadPart;
}

static void shim_srfDraw(void) {
    uint32_t srf = ARG(0);
    if (!g_srfDraw) {
        HMODULE h = LoadLibraryA("dmix.dll");
        g_srfDraw = h ? (fn1_t)GetProcAddress(h, "_srfDraw@4") : NULL;
    }
    g_eax = g_srfDraw ? g_srfDraw(srf) : 0xFFFFFFFFu;
    POP_STDCALL(1);
    if (g_frame_ms <= 0) return;

    LONGLONG now = qpc_now(), period = (LONGLONG)(g_frame_ms * g_qpc_ms);
    if (g_next_frame && now < g_next_frame) {
        mach_leave();
        for (;;) {
            LONGLONG left = g_next_frame - qpc_now();
            if (left <= 0) break;
            double ms = left / g_qpc_ms;
            if (ms > 2.0) Sleep((DWORD)(ms - 1.0));   /* 1 ms timer: see fixes_init */
            else YieldProcessor();
        }
        mach_enter();
        now = qpc_now();
    }
    /* Next deadline one period on; if we fell behind, start again from now
     * rather than racing to catch up. */
    g_next_frame = (g_next_frame && now - g_next_frame < period) ? g_next_frame + period
                                                                 : now + period;
}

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

/* --------------------------------------------------------------------
 * Hooks inside dmix.dll (Intel RDX). dmix runs as the original native DLL,
 * so these patch its own import table; they are ordinary native functions.
 * -------------------------------------------------------------------- */
static int g_gdi_display = 1;       /* [nedrecomp] Display=gdi (default) | ddraw */

static int patch_import(HMODULE mod, const char* dll, const char* name, void* hook, void** orig) {
    uint8_t* b = (uint8_t*)mod;
    IMAGE_NT_HEADERS32* nt = (IMAGE_NT_HEADERS32*)(b + ((IMAGE_DOS_HEADER*)b)->e_lfanew);
    IMAGE_DATA_DIRECTORY dd = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    for (IMAGE_IMPORT_DESCRIPTOR* d = (IMAGE_IMPORT_DESCRIPTOR*)(b + dd.VirtualAddress);
         dd.VirtualAddress && d->Name; d++) {
        if (_stricmp((const char*)(b + d->Name), dll)) continue;
        IMAGE_THUNK_DATA32* ilt = (IMAGE_THUNK_DATA32*)(b + (d->OriginalFirstThunk ? d->OriginalFirstThunk : d->FirstThunk));
        IMAGE_THUNK_DATA32* iat = (IMAGE_THUNK_DATA32*)(b + d->FirstThunk);
        for (; ilt->u1.AddressOfData; ilt++, iat++) {
            if (ilt->u1.Ordinal & IMAGE_ORDINAL_FLAG32) continue;
            IMAGE_IMPORT_BY_NAME* ibn = (IMAGE_IMPORT_BY_NAME*)(b + ilt->u1.AddressOfData);
            if (strcmp((const char*)ibn->Name, name)) continue;
            DWORD old;
            VirtualProtect(&iat->u1.Function, 4, PAGE_READWRITE, &old);
            if (orig) *orig = (void*)(uintptr_t)iat->u1.Function;
            iat->u1.Function = (DWORD)(uintptr_t)hook;
            VirtualProtect(&iat->u1.Function, 4, old, &old);
            return 1;
        }
    }
    fixes_log("[fix] %s has no import %s!%s to hook\n", "dmix.dll", dll, name);
    return 0;
}

/* Fix 8: the Intel RDX effect registrations live in HKCU, so no admin and no
 * .reg file. dmix looks each effect's module up under
 * HKLM\SOFTWARE\Intel\RDX\Effects\{GUID}\Intel; those opens are redirected to
 * HKCU\Software\NightmareNedRecomp\Intel\RDX\..., which fixes_init fills in
 * from the disc's SETUP.INS registrations. */
#define RDX_HKCU_ROOT "Software\\NightmareNedRecomp\\"
static const struct { const char* guid; const char* name; const char* module; } g_rdx_fx[] = {
    { "{04D591C0-1DC2-11cf-95D6-00AA006D7CE1}", "FX_FULL_SCREEN",   "dino2d.dll" },
    { "{04D591C2-1DC2-11cf-95D6-00AA006D7CE1}", "FX_MODEX_DISPLAY", "dmix.dll" },
    { "{78B22760-0F77-11cf-95D6-00AA006D7CE1}", "FX_SMORPH",        "dino2d.dll" },
    { "{78B22761-0F77-11cf-95D6-00AA006D7CE1}", "FX_HORIZ_SHEAR",   "dino2d.dll" },
    { "{78B22762-0F77-11cf-95D6-00AA006D7CE1}", "FX_VERT_SHEAR",    "dino2d.dll" },
    { "{78B22763-0F77-11cf-95D6-00AA006D7CE1}", "FX_HORIZ_FLIP",    "dino2d.dll" },
    { "{78B22764-0F77-11cf-95D6-00AA006D7CE1}", "FX_VERT_FLIP",     "dino2d.dll" },
    { "{F601BD60-FF41-11cf-9B66-00AA006D7CE1}", "FX_MAP_RGB16BIT",  "dmix.dll" },
    { "{FE576D81-6C5B-11cf-95D6-00AA006D7CE1}", "FX_MAP_CLUT8",     "dino2d.dll" },
};

static void rdx_registry_init(void) {
    char path[256];
    for (int i = 0; i < (int)(sizeof g_rdx_fx / sizeof g_rdx_fx[0]); i++) {
        HKEY k;
        _snprintf(path, sizeof path, RDX_HKCU_ROOT "Intel\\RDX\\Effects\\%s", g_rdx_fx[i].guid);
        if (RegCreateKeyExA(HKEY_CURRENT_USER, path, 0, NULL, 0, KEY_WRITE, NULL, &k, NULL) == ERROR_SUCCESS) {
            RegSetValueExA(k, NULL, 0, REG_SZ, (const BYTE*)g_rdx_fx[i].name, (DWORD)strlen(g_rdx_fx[i].name) + 1);
            RegCloseKey(k);
        }
        strcat(path, "\\Intel");
        if (RegCreateKeyExA(HKEY_CURRENT_USER, path, 0, NULL, 0, KEY_WRITE, NULL, &k, NULL) == ERROR_SUCCESS) {
            RegSetValueExA(k, NULL, 0, REG_SZ, (const BYTE*)g_rdx_fx[i].module, (DWORD)strlen(g_rdx_fx[i].module) + 1);
            RegCloseKey(k);
        }
    }
}

static LONG (WINAPI *real_RegOpenKeyExA)(HKEY, LPCSTR, DWORD, REGSAM, PHKEY);
static LONG WINAPI hook_RegOpenKeyExA(HKEY key, LPCSTR sub, DWORD opt, REGSAM sam, PHKEY out) {
    if (key == HKEY_LOCAL_MACHINE && sub && !_strnicmp(sub, "SOFTWARE\\Intel\\RDX", 18)) {
        char path[512];
        _snprintf(path, sizeof path, RDX_HKCU_ROOT "%s", sub + 9);   /* drop "SOFTWARE\" */
        path[sizeof path - 1] = 0;
        return real_RegOpenKeyExA(HKEY_CURRENT_USER, path, opt, sam, out);
    }
    return real_RegOpenKeyExA(key, sub, opt, sam, out);
}

/* Fix 7: no 8-bit desktop needed.
 *
 * The game's back surface is 8-bit; RDX refuses to present it to a window of
 * any other depth (-34, see docs/ANALYSIS.md). RDX has three presenters --
 * DirectDraw, DCI, GDI -- and picks the first that loads. We hide DirectDraw
 * and DCI from it, tell its GDI presenter the desktop is 8-bit, and give the
 * 8-bit DIB it draws with (SetDIBitsToDevice, DIB_RGB_COLORS) the game's own
 * palette. GDI then converts to the real desktop format.
 *
 * The palette: the game keeps its 256 PALETTEENTRYs at 0x4C3740 and only
 * ever handed them to DirectDraw, from its FX_DDRAW_RENDER_CALLBACK
 * (0x446A40: CreatePalette / SetPalette / SetEntries). Without DirectDraw
 * that callback has nothing to do, so its effect is accepted without being
 * applied (shim_objApplyEffect below), and the table is read here instead,
 * every frame. */
#define NED_PALETTE 0x004C3740u

static HMODULE (WINAPI *real_LoadLibraryA)(LPCSTR);
static HMODULE WINAPI hook_LoadLibraryA(LPCSTR name) {
    const char* base = name ? strrchr(name, '\\') : NULL;
    base = base ? base + 1 : name;
    if (base && (!_stricmp(base, "ddraw.dll") || !_stricmp(base, "dciman32.dll"))) {
        SetLastError(ERROR_MOD_NOT_FOUND);
        return NULL;
    }
    return real_LoadLibraryA(name);
}

static int (WINAPI *real_GetDeviceCaps)(HDC, int);
static int WINAPI hook_GetDeviceCaps(HDC dc, int index) {
    return index == BITSPIXEL ? 8 : real_GetDeviceCaps(dc, index);
}

static int (WINAPI *real_SetDIBitsToDevice)(HDC, int, int, DWORD, DWORD, int, int, UINT, UINT,
                                            const VOID*, const BITMAPINFO*, UINT);
static int WINAPI hook_SetDIBitsToDevice(HDC dc, int xd, int yd, DWORD w, DWORD h, int xs, int ys,
                                         UINT start, UINT lines, const VOID* bits,
                                         const BITMAPINFO* bmi, UINT usage) {
    if (!bmi || bmi->bmiHeader.biBitCount != 8)
        return real_SetDIBitsToDevice(dc, xd, yd, w, h, xs, ys, start, lines, bits, bmi, usage);
    struct { BITMAPINFOHEADER h; RGBQUAD c[256]; } info;
    info.h = bmi->bmiHeader;
    info.h.biClrUsed = 256;
    info.h.biClrImportant = 0;
    const PALETTEENTRY* pal = (const PALETTEENTRY*)(uintptr_t)NED_PALETTE;
    for (int i = 0; i < 256; i++) {
        info.c[i].rgbRed = pal[i].peRed;
        info.c[i].rgbGreen = pal[i].peGreen;
        info.c[i].rgbBlue = pal[i].peBlue;
        info.c[i].rgbReserved = 0;
    }
    return real_SetDIBitsToDevice(dc, xd, yd, w, h, xs, ys, start, lines, bits,
                                  (const BITMAPINFO*)&info, DIB_RGB_COLORS);
}

/* objApplyEffect(obj, GUID effect [16 bytes by value], param, flags) */
typedef uint32_t (__stdcall *fx7_t)(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
static fx7_t g_objApplyEffect;
static GUID g_fx_ddraw_cb;
static int g_fx_ddraw_cb_known;

static void shim_objApplyEffect(void) {
    if (!g_objApplyEffect) {
        HMODULE h = LoadLibraryA("dmix.dll");
        g_objApplyEffect = h ? (fx7_t)GetProcAddress(h, "_objApplyEffect@28") : NULL;
    }
    if (!g_fx_ddraw_cb_known) {
        HMODULE d2 = LoadLibraryA("Dino2d.dll");
        const GUID* g = d2 ? (const GUID*)GetProcAddress(d2, "FX_DDRAW_RENDER_CALLBACK") : NULL;
        if (g) g_fx_ddraw_cb = *g;
        g_fx_ddraw_cb_known = 1;
    }
    uint32_t a[7];
    for (int i = 0; i < 7; i++) a[i] = ARG(i);
    if (g_gdi_display && !memcmp(&a[1], &g_fx_ddraw_cb, sizeof(GUID))) {
        g_eax = 0;   /* nothing to render into: the palette is read directly */
    } else {
        g_eax = g_objApplyEffect ? g_objApplyEffect(a[0], a[1], a[2], a[3], a[4], a[5], a[6])
                                 : 0xFFFFFFFFu;
    }
    POP_STDCALL(7);
}

void fixes_patch_rdx(void) {
    HMODULE dmix = GetModuleHandleA("dmix.dll");
    if (!dmix) {
        fixes_log("[fix] dmix.dll is not loaded; RDX hooks not installed\n");
        return;
    }
    patch_import(dmix, "ADVAPI32.dll", "RegOpenKeyExA", (void*)hook_RegOpenKeyExA, (void**)&real_RegOpenKeyExA);
    if (g_gdi_display) {
        patch_import(dmix, "KERNEL32.dll", "LoadLibraryA", (void*)hook_LoadLibraryA, (void**)&real_LoadLibraryA);
        patch_import(dmix, "GDI32.dll", "GetDeviceCaps", (void*)hook_GetDeviceCaps, (void**)&real_GetDeviceCaps);
        patch_import(dmix, "GDI32.dll", "SetDIBitsToDevice", (void*)hook_SetDIBitsToDevice, (void**)&real_SetDIBitsToDevice);
    }
    fixes_log("[fix] RDX: effects registry in HKCU; display through %s\n",
              g_gdi_display ? "GDI (no DirectDraw, no 8-bit desktop needed)" : "DirectDraw");
}

/* -------------------------------------------------------------------- */

native32_shim_t g_shims[] = {
    { "_objApplyEffect@28",         shim_objApplyEffect },
    { "GetPrivateProfileStringA",   shim_GetPrivateProfileStringA },
    { "GetPrivateProfileIntA",      shim_GetPrivateProfileIntA },
    { "WritePrivateProfileStringA", shim_WritePrivateProfileStringA },
    { "_objSetDestination@8",       shim_objSetDestination },
    { "_objSetVisibility@8",        shim_objSetVisibility },
    { "_objSetDrawOrder@8",         shim_objSetDrawOrder },
    { "_hbmpSetTransparencyColor@8", shim_hbmpSetTransparency },
    { "_srfDraw@4",                 shim_srfDraw },
};
const int g_nshims = (int)(sizeof g_shims / sizeof g_shims[0]);

void fixes_init(const char* gamedir) {
    char path[MAX_PATH];
    lstrcpynA(g_gamedir, gamedir, MAX_PATH);
    _snprintf(path, MAX_PATH, "%snedrecomp.log", g_gamedir);
    path[MAX_PATH - 1] = 0;
    g_log = fopen(path, "w");

    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    g_qpc_ms = f.QuadPart / 1000.0;
    _snprintf(path, MAX_PATH, "%sned.ini", g_gamedir);
    path[MAX_PATH - 1] = 0;
    g_frame_ms = (double)GetPrivateProfileIntA("nedrecomp", "FrameMs", 83, path);
    char display[16];
    GetPrivateProfileStringA("nedrecomp", "Display", "gdi", display, sizeof display, path);
    g_gdi_display = _stricmp(display, "ddraw") != 0;
    rdx_registry_init();
    timeBeginPeriod(1);    /* Sleep(1) means 1 ms, not the default 15.6 */
    fixes_log("[fix] frame pacing: %s\n", g_frame_ms > 0 ? "on" : "off");
    if (g_frame_ms > 0) fixes_log("[fix] at most one frame per %.0f ms\n", g_frame_ms);
}
