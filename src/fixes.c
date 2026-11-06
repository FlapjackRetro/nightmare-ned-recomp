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
    if (g == &g_guard[1]) interp_visibility(obj, arg);   /* objSetVisibility */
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
        g_eax = RDX_CALL(g->real(obj, arg));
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
 * FrameMs comes from [nedrecomp] in ned.ini; 0 turns it off. The default is
 * 40 (25 fps): at 83 the gameplay's frame-driven animation fell behind its
 * clock-driven motion (Ned against the hospital-hallway autoscroller), and 25
 * was the rate where they matched by eye.
 * The wait gives the machine up, so the loader and sound threads run.
 * -------------------------------------------------------------------- */
typedef uint32_t (__stdcall *fn1_t)(uint32_t);
static fn1_t g_srfDraw;
static double g_frame_ms = 40.0, g_qpc_ms;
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
    POP_STDCALL(1);
    rdx_note("_srfDraw@4");
    LONGLONG period = (LONGLONG)(g_frame_ms * g_qpc_ms);

    /* Interpolation: the in-between frames first, then the game's frame when
     * it is due. Without it (the default): the game's frame now, then wait. */
    int interp = g_interp_on && g_srfDraw && g_frame_ms > 0 && g_next_frame;
    /* While the scene is being built or torn down (a level loading), every
     * frame is drawn the vanilla way, at once: drawn late, it could show
     * memory the loader thread has freed or reused in the meantime. */
    int unsettled = interp && !interp_settled();
    if (unsettled)
        interp = 0;
    if (g_interp_on) interp_trace_movers();
    /* The game's frame is drawn at the end of the wait, so the scene must stay
     * as the game left it until then: no other thread may change it through
     * RDX meanwhile (the loader replacing images crashed RDXP5.DLL). Without
     * interpolation the frame is drawn right away, as the game always did. */
    if (interp) {
        rdx_hold();
        int n = interp_present(g_srfDraw, srf, g_next_frame - period, g_next_frame, g_qpc_ms);
        trace_note("  interp %d in-between(s)\n", n);
    } else {
        if (unsettled) trace_note("  interp off: scene changed in the last frames\n");
        g_eax = g_srfDraw ? RDX_CALL(g_srfDraw(srf)) : 0xFFFFFFFFu;
    }
    if (g_frame_ms <= 0) {
        trace_frame();
        interp_end_frame();
        return;
    }

    LONGLONG now = qpc_now();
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
    if (interp) {
        g_eax = RDX_CALL(g_srfDraw(srf)); /* the game's own frame, at its time */
        rdx_release();
    }
    trace_frame();
    interp_end_frame();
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
static int g_want_interp;
static int g_want_serial;           /* [nedrecomp] InterpSerialize=0 to test without (default 1) */           /* [nedrecomp] Interpolate=1 (default 0) */

static int patch_import_q(HMODULE mod, const char* dll, const char* name, void* hook, void** orig, int quiet) {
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
    if (!quiet) fixes_log("[fix] %s has no import %s!%s to hook\n", "dmix.dll", dll, name);
    return 0;
}
static int patch_import(HMODULE mod, const char* dll, const char* name, void* hook, void** orig) {
    return patch_import_q(mod, dll, name, hook, orig, 0);
}
static int patch_import_quiet(HMODULE mod, const char* dll, const char* name, void* hook) {
    return patch_import_q(mod, dll, name, hook, NULL, 1);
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

/* --------------------------------------------------------------------
 * Fix 9: a bigger, resizable window.
 *
 * The game makes one window (0x4460E2) sized for a 640x480 client area.
 * Scale=N in [nedrecomp] makes it N times that; Resizable=1 adds a sizing
 * frame and maximize button. RDX is told the client area is still 640x480
 * (its GetClientRect / MoveWindow on that window are hooked), and every draw
 * it makes is stretched -- nearest neighbour, 4:3 kept, black bars -- in
 * hook_SetDIBitsToDevice. The game reads input through DirectInput
 * (relative), so no mouse coordinates need translating.
 * -------------------------------------------------------------------- */
#define NED_W 640
#define NED_H 480
static int g_scale = 2, g_resizable = 1;
static HWND g_game_wnd;

static void scaled_window_size(DWORD style, DWORD exstyle, int* w, int* h) {
    RECT r = { 0, 0, NED_W * g_scale, NED_H * g_scale };
    AdjustWindowRectEx(&r, style, FALSE, exstyle);
    *w = r.right - r.left;
    *h = r.bottom - r.top;
}

static void shim_CreateWindowExA(void) {
    DWORD exstyle = ARG(0), style = ARG(3);
    int x = (int)ARG(4), y = (int)ARG(5), w = (int)ARG(6), h = (int)ARG(7);
    int is_game = !(style & WS_CHILD) && !g_game_wnd;
    if (is_game) {
        if (g_resizable) style |= WS_THICKFRAME | WS_MAXIMIZEBOX | WS_SYSMENU | WS_MINIMIZEBOX;
        scaled_window_size(style, exstyle, &w, &h);
    }
    HWND wnd = CreateWindowExA(exstyle, (LPCSTR)(uintptr_t)ARG(1), (LPCSTR)(uintptr_t)ARG(2),
                               style, x, y, w, h, (HWND)(uintptr_t)ARG(8),
                               (HMENU)(uintptr_t)ARG(9), (HINSTANCE)(uintptr_t)ARG(10),
                               (LPVOID)(uintptr_t)ARG(11));
    if (is_game && wnd) {
        g_game_wnd = wnd;
        fixes_log("[fix] window: %dx%d client (scale %d)%s\n", NED_W * g_scale, NED_H * g_scale,
                  g_scale, g_resizable ? ", resizable" : "");
    }
    g_eax = (uint32_t)(uintptr_t)wnd;
    POP_STDCALL(12);
}

/* The game's own MoveWindow on its window (PosWindow / Orgx / Orgy in
 * ned.ini) keeps the position and gets the scaled size. */
static void shim_MoveWindow(void) {
    HWND wnd = (HWND)(uintptr_t)ARG(0);
    int x = (int)ARG(1), y = (int)ARG(2), w = (int)ARG(3), h = (int)ARG(4);
    if (wnd && wnd == g_game_wnd)
        scaled_window_size((DWORD)GetWindowLongA(wnd, GWL_STYLE),
                           (DWORD)GetWindowLongA(wnd, GWL_EXSTYLE), &w, &h);
    g_eax = MoveWindow(wnd, x, y, w, h, (BOOL)ARG(5));
    POP_STDCALL(6);
}

static BOOL (WINAPI *real_GetClientRect)(HWND, LPRECT);
static BOOL WINAPI hook_GetClientRect(HWND wnd, LPRECT r) {
    if (wnd && wnd == g_game_wnd && r) {
        SetRect(r, 0, 0, NED_W, NED_H);
        return TRUE;
    }
    return real_GetClientRect(wnd, r);
}

static BOOL (WINAPI *real_dmix_MoveWindow)(HWND, int, int, int, int, BOOL);
static BOOL WINAPI hook_dmix_MoveWindow(HWND wnd, int x, int y, int w, int h, BOOL repaint) {
    if (wnd && wnd == g_game_wnd) return TRUE;    /* our size, not RDX's */
    return real_dmix_MoveWindow(wnd, x, y, w, h, repaint);
}

/* Where the 640x480 picture goes in the real client area: as large as fits,
 * 4:3, centred. Paints the bars black when the area is not 4:3. */
static void game_viewport(HDC dc, RECT* vp) {
    RECT c;
    GetClientRect(g_game_wnd, &c);
    int cw = c.right, ch = c.bottom;
    int vw = cw, vh = cw * NED_H / NED_W;
    if (vh > ch) { vh = ch; vw = ch * NED_W / NED_H; }
    int vx = (cw - vw) / 2, vy = (ch - vh) / 2;
    SetRect(vp, vx, vy, vx + vw, vy + vh);
    if (vw != cw || vh != ch) {
        HBRUSH black = (HBRUSH)GetStockObject(BLACK_BRUSH);
        RECT bar;
        SetRect(&bar, 0, 0, cw, vy);            FillRect(dc, &bar, black);
        SetRect(&bar, 0, vy + vh, cw, ch);      FillRect(dc, &bar, black);
        SetRect(&bar, 0, vy, vx, vy + vh);      FillRect(dc, &bar, black);
        SetRect(&bar, vx + vw, vy, cw, vy + vh); FillRect(dc, &bar, black);
    }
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
    /* Unscaled when there is nothing to scale, or for a banded draw (a
     * subset of scan lines), which StretchDIBits cannot express. */
    int full = start == 0 && lines == (UINT)labs(bmi->bmiHeader.biHeight);
    if (!g_game_wnd || (g_scale == 1 && !g_resizable) || !full) {
        static int warned;
        if (!full && !warned++) fixes_log("[fix] RDX drew in bands; that draw is not scaled\n");
        return real_SetDIBitsToDevice(dc, xd, yd, w, h, xs, ys, start, lines, bits,
                                      (const BITMAPINFO*)&info, DIB_RGB_COLORS);
    }
    RECT vp;
    game_viewport(dc, &vp);
    int vw = vp.right - vp.left, vh = vp.bottom - vp.top;
    int dx = vp.left + xd * vw / NED_W, dy = vp.top + yd * vh / NED_H;
    int dw = vp.left + (xd + (int)w) * vw / NED_W - dx;
    int dh = vp.top + (yd + (int)h) * vh / NED_H - dy;
    SetStretchBltMode(dc, COLORONCOLOR);       /* nearest neighbour: crisp pixels */
    /* For a bottom-up DIB both calls measure ys from the bottom row, so the
     * source rectangle carries over unchanged. */
    int r = StretchDIBits(dc, dx, dy, dw, dh, xs, ys, (int)w, (int)h, bits,
                          (const BITMAPINFO*)&info, DIB_RGB_COLORS, SRCCOPY);
    return r == GDI_ERROR ? 0 : (int)h;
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
    trace_note("  rdx  _objApplyEffect@28\n");
    if (g_gdi_display && !memcmp(&a[1], &g_fx_ddraw_cb, sizeof(GUID))) {
        g_eax = 0;   /* nothing to render into: the palette is read directly */
    } else {
        g_eax = g_objApplyEffect ? RDX_CALL(g_objApplyEffect(a[0], a[1], a[2], a[3], a[4], a[5], a[6]))
                                 : 0xFFFFFFFFu;
    }
    POP_STDCALL(7);
}

/* --------------------------------------------------------------------
 * Fix 12: room after every large buffer.
 *
 * RDX's row blitter (RDXP5.DLL+0x7F70, rep movsd per row) reads past the end
 * of its source buffer on some level loads. Under Windows 95 the bytes after
 * a heap block were more heap and it went unnoticed; today a large block gets
 * pages of its own and the first byte after it is unmapped, so the game dies
 * (the read is always of a page's first byte). Every allocation of LARGE_MIN
 * bytes or more, by the game or by the RDX DLLs, gets PAD zeroed bytes more.
 * (The crashes that prompted this were the delete bug, fix 14; this stays as
 * a cheap safety net.)
 * Blocks under LARGE_MIN are never padded, so a block of LARGE_MIN + PAD or
 * more is always a padded one and HeapSize can report the size asked for.
 * [nedrecomp] PadBuffers=0 turns this off.
 */
#define LARGE_MIN (64u << 10)
#define PAD       (4u << 10)    /* a few rows of the widest image; was 64 KB, too much memory */
static int g_pad = 1;

static SIZE_T padded(SIZE_T n) { return n >= LARGE_MIN ? n + PAD : n; }

static LPVOID (WINAPI *k_HeapAlloc)(HANDLE, DWORD, SIZE_T);
static LPVOID (WINAPI *k_HeapReAlloc)(HANDLE, DWORD, LPVOID, SIZE_T);
static SIZE_T (WINAPI *k_HeapSize)(HANDLE, DWORD, LPCVOID);
static HGLOBAL (WINAPI *k_GlobalAlloc)(UINT, SIZE_T);
static HGLOBAL (WINAPI *k_GlobalReAlloc)(HGLOBAL, SIZE_T, UINT);

static LPVOID WINAPI pad_HeapAlloc(HANDLE h, DWORD f, SIZE_T n) {
    if (n >= LARGE_MIN) f |= HEAP_ZERO_MEMORY;
    return k_HeapAlloc(h, f, padded(n));
}
static LPVOID WINAPI pad_HeapReAlloc(HANDLE h, DWORD f, LPVOID p, SIZE_T n) {
    if (n >= LARGE_MIN) f |= HEAP_ZERO_MEMORY;   /* zeroes the growth, pad included */
    return k_HeapReAlloc(h, f, p, padded(n));
}
static SIZE_T WINAPI pad_HeapSize(HANDLE h, DWORD f, LPCVOID p) {
    SIZE_T n = k_HeapSize(h, f, p);
    return (n != (SIZE_T)-1 && n >= LARGE_MIN + PAD) ? n - PAD : n;
}
static HGLOBAL WINAPI pad_GlobalAlloc(UINT f, SIZE_T n) {
    if (n >= LARGE_MIN) f |= GMEM_ZEROINIT;
    return k_GlobalAlloc(f, padded(n));
}
static HGLOBAL WINAPI pad_GlobalReAlloc(HGLOBAL g, SIZE_T n, UINT f) {
    if (f & GMEM_MODIFY) return k_GlobalReAlloc(g, n, f);   /* size not used */
    if (n >= LARGE_MIN) f |= GMEM_ZEROINIT;
    return k_GlobalReAlloc(g, padded(n), f);
}

/* The game's own calls, in the lifted model. */
static void shim_HeapAlloc(void) {
    g_eax = (uint32_t)(uintptr_t)(g_pad ? pad_HeapAlloc : k_HeapAlloc)(
        (HANDLE)(uintptr_t)ARG(0), ARG(1), ARG(2));
    POP_STDCALL(3);
}
static void shim_HeapReAlloc(void) {
    g_eax = (uint32_t)(uintptr_t)(g_pad ? pad_HeapReAlloc : k_HeapReAlloc)(
        (HANDLE)(uintptr_t)ARG(0), ARG(1), (LPVOID)(uintptr_t)ARG(2), ARG(3));
    POP_STDCALL(4);
}
static void shim_HeapSize(void) {
    g_eax = (uint32_t)(g_pad ? pad_HeapSize : k_HeapSize)(
        (HANDLE)(uintptr_t)ARG(0), ARG(1), (LPCVOID)(uintptr_t)ARG(2));
    POP_STDCALL(3);
}
static void shim_GlobalAlloc(void) {
    g_eax = (uint32_t)(uintptr_t)(g_pad ? pad_GlobalAlloc : k_GlobalAlloc)(ARG(0), ARG(1));
    POP_STDCALL(2);
}

static void pad_init(void) {
    HMODULE k = GetModuleHandleA("KERNEL32.dll");
    k_HeapAlloc = (void*)GetProcAddress(k, "HeapAlloc");
    k_HeapReAlloc = (void*)GetProcAddress(k, "HeapReAlloc");
    k_HeapSize = (void*)GetProcAddress(k, "HeapSize");
    k_GlobalAlloc = (void*)GetProcAddress(k, "GlobalAlloc");
    k_GlobalReAlloc = (void*)GetProcAddress(k, "GlobalReAlloc");
}

/* The RDX DLLs' calls: patched in their import tables. rdxp5 / rdxmmx are
 * loaded here if dmix has not loaded them yet (it picks one by CPU later). */
static void pad_patch_rdx(void) {
    if (!g_pad) return;
    static const char* mods[] = { "dmix.dll", "Dino2d.dll", "rdxp5.dll", "rdxmmx.dll" };
    for (int i = 0; i < 4; i++) {
        HMODULE m = LoadLibraryA(mods[i]);
        if (!m) continue;
        patch_import_quiet(m, "KERNEL32.dll", "HeapAlloc", (void*)pad_HeapAlloc);
        patch_import_quiet(m, "KERNEL32.dll", "HeapReAlloc", (void*)pad_HeapReAlloc);
        patch_import_quiet(m, "KERNEL32.dll", "GlobalAlloc", (void*)pad_GlobalAlloc);
        patch_import_quiet(m, "KERNEL32.dll", "GlobalReAlloc", (void*)pad_GlobalReAlloc);
    }
    fixes_log("[fix] buffers of %u KB or more get %u KB of room after them\n", LARGE_MIN >> 10, PAD >> 10);
}

/* Fix 13: a fault in RDXP5's row blitter skips that one blit.
 *
 * The blitter at RDXP5.DLL+0x7C10 (seven pushes, a row loop picked by
 * alignment, then one shared exit at +0x7F7B: seven pops and ret) is
 * sometimes handed a source it cannot read: an image with no pixels yet
 * (address 0) during a level load, or one row past the end of a buffer (fix
 * 12 pads those). Nothing in between moves the stack, so on a fault inside it
 * the exit can simply be taken: that image is not drawn this frame, and the
 * game carries on. The exit's bytes are checked first, so a different build
 * of the DLL is left alone. [nedrecomp] SkipBadBlits=0 turns this off. */
#define BLIT_START 0x7C17u
#define BLIT_EXIT  0x7F7Bu
static int g_skip_blits = 1;
static uintptr_t g_rdxp5;
static int g_rdxp5_ok;

static LONG WINAPI blit_recover(EXCEPTION_POINTERS* ep) {
    static volatile LONG skipped;
    EXCEPTION_RECORD* r = ep->ExceptionRecord;
    if (r->ExceptionCode != EXCEPTION_ACCESS_VIOLATION || !g_rdxp5_ok) return EXCEPTION_CONTINUE_SEARCH;
    uintptr_t pc = (uintptr_t)r->ExceptionAddress;
    if (pc < g_rdxp5 + BLIT_START || pc >= g_rdxp5 + BLIT_EXIT) return EXCEPTION_CONTINUE_SEARCH;
    LONG n = InterlockedIncrement(&skipped);
    if (n <= 10 || (n & (n - 1)) == 0)
        fixes_log("[fix] RDXP5 blit at +0x%X could not read 0x%08X; skipped (%ld so far)\n",
                  (unsigned)(pc - g_rdxp5), (unsigned)r->ExceptionInformation[1], (long)n);
    ep->ContextRecord->Eip = (DWORD)(g_rdxp5 + BLIT_EXIT);
    return EXCEPTION_CONTINUE_EXECUTION;
}

static void blit_recover_init(void) {
    if (!g_skip_blits) return;
    HMODULE m = LoadLibraryA("rdxp5.dll");
    static const uint8_t exit_code[] = { 0x5D, 0x5F, 0x5E, 0x5A, 0x59, 0x5B, 0x58, 0xC3 };
    static const uint8_t entry_code[] = { 0x50, 0x53, 0x51, 0x52, 0x56, 0x57, 0x55 };
    if (!m) return;
    g_rdxp5 = (uintptr_t)m;
    g_rdxp5_ok = !memcmp((void*)(g_rdxp5 + BLIT_EXIT), exit_code, sizeof exit_code) &&
                 !memcmp((void*)(g_rdxp5 + BLIT_START - 7), entry_code, sizeof entry_code);
    if (!g_rdxp5_ok) {
        fixes_log("[fix] RDXP5.DLL is not the build this fix knows; bad blits not skipped\n");
        return;
    }
    AddVectoredExceptionHandler(1, blit_recover);   /* first in line */
    fixes_log("[fix] unreadable RDXP5 blits are skipped instead of crashing\n");
}

int fixes_serial_wanted(void) { return g_want_serial; }

/* Crash report: any fault, in any module or in lifted code. Logged before the
 * crash goes on as it would have (this handler is last in line, so the blit
 * fix and native32's own handling see it first). Faults native32 takes on
 * purpose (executing a non-executable page: a callback into lifted code) are
 * not reported. Up to four reports, in case the first was handled after all. */
static LONG WINAPI fault_report(EXCEPTION_POINTERS* ep) {
    static volatile LONG reports;
    EXCEPTION_RECORD* r = ep->ExceptionRecord;
    const char* what;
    switch (r->ExceptionCode) {
    case EXCEPTION_ACCESS_VIOLATION:
        if (r->ExceptionInformation[0] == 8) return EXCEPTION_CONTINUE_SEARCH;
        what = r->ExceptionInformation[0] ? "write to" : "read of"; break;
    case EXCEPTION_STACK_OVERFLOW:      what = "stack overflow"; break;
    case EXCEPTION_INT_DIVIDE_BY_ZERO:  what = "divide by zero"; break;
    case EXCEPTION_ILLEGAL_INSTRUCTION: what = "illegal instruction"; break;
    case EXCEPTION_PRIV_INSTRUCTION:    what = "privileged instruction"; break;
    default: return EXCEPTION_CONTINUE_SEARCH;
    }
    if (InterlockedIncrement(&reports) > 4) return EXCEPTION_CONTINUE_SEARCH;
    HMODULE m = NULL;
    char name[MAX_PATH] = "?";
    const char* base = "?";
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                           GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCSTR)r->ExceptionAddress, &m) && m) {
        GetModuleFileNameA(m, name, MAX_PATH);
        base = strrchr(name, '\\');
        base = base ? base + 1 : name;
    }
    CONTEXT* c = ep->ContextRecord;
    if (r->ExceptionCode == EXCEPTION_ACCESS_VIOLATION)
        fixes_log("[crash] %s+0x%X (0x%08X): %s 0x%08X\n", base,
                  (unsigned)((uintptr_t)r->ExceptionAddress - (uintptr_t)m),
                  (unsigned)(uintptr_t)r->ExceptionAddress, what,
                  (unsigned)r->ExceptionInformation[1]);
    else
        fixes_log("[crash] %s+0x%X (0x%08X): %s\n", base,
                  (unsigned)((uintptr_t)r->ExceptionAddress - (uintptr_t)m),
                  (unsigned)(uintptr_t)r->ExceptionAddress, what);
    fixes_log("[crash]   thread %lu; last game function sub_%08X; last RDX call %s\n",
              GetCurrentThreadId(), g_cur_func, rdx_last_call());
    fixes_log("[crash]   eax %08X ebx %08X ecx %08X edx %08X esi %08X edi %08X ebp %08X esp %08X\n",
              (unsigned)c->Eax, (unsigned)c->Ebx, (unsigned)c->Ecx, (unsigned)c->Edx,
              (unsigned)c->Esi, (unsigned)c->Edi, (unsigned)c->Ebp, (unsigned)c->Esp);
    fixes_log("[crash]   guest eax %08X ecx %08X edx %08X esp %08X\n", g_eax, g_ecx, g_edx, g_esp);
    if (g_want_interp) interp_report();
    return EXCEPTION_CONTINUE_SEARCH;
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
        patch_import(dmix, "USER32.dll", "GetClientRect", (void*)hook_GetClientRect, (void**)&real_GetClientRect);
        patch_import(dmix, "USER32.dll", "MoveWindow", (void*)hook_dmix_MoveWindow, (void**)&real_dmix_MoveWindow);
    }
    pad_patch_rdx();
    blit_recover_init();
    interp_init(g_want_interp);
    AddVectoredExceptionHandler(0, fault_report);   /* last in line: report only */
    fixes_log("[fix] RDX: effects registry in HKCU; display through %s\n",
              g_gdi_display ? "GDI (no DirectDraw, no 8-bit desktop needed)" : "DirectDraw");
}

/* --------------------------------------------------------------------
 * Why did it stop? The game quits silently when something it needs fails;
 * log every way out, with the game function that asked and its caller. */
static uint32_t ret_addr(void) { return MEM32(g_esp); }

static void shim_ExitProcess(void) {
    fixes_log("[exit] ExitProcess(%u) from sub_%08X (return 0x%08X)\n",
              ARG(0), g_cur_func, ret_addr());
    ExitProcess(ARG(0));
}
static void shim_TerminateProcess(void) {
    fixes_log("[exit] TerminateProcess(%08X, %u) from sub_%08X (return 0x%08X)\n",
              ARG(0), ARG(1), g_cur_func, ret_addr());
    g_eax = TerminateProcess((HANDLE)(uintptr_t)ARG(0), ARG(1));
    POP_STDCALL(2);
}
static void shim_PostQuitMessage(void) {
    fixes_log("[exit] PostQuitMessage(%d) from sub_%08X (return 0x%08X)\n",
              (int)ARG(0), g_cur_func, ret_addr());
    PostQuitMessage((int)ARG(0));
    POP_STDCALL(1);
}
static void shim_MessageBoxA(void) {
    HWND w = (HWND)(uintptr_t)ARG(0);
    const char* text = (const char*)(uintptr_t)ARG(1);
    const char* cap = (const char*)(uintptr_t)ARG(2);
    UINT type = ARG(3);
    fixes_log("[msg] MessageBox \"%s\": \"%s\" from sub_%08X (return 0x%08X)\n",
              cap ? cap : "", text ? text : "", g_cur_func, ret_addr());
    POP_STDCALL(4);
    mach_leave();                      /* a modal box: let the other threads run */
    int r = MessageBoxA(w, text, cap, type);
    mach_enter();
    g_eax = (uint32_t)r;
}

/* -------------------------------------------------------------------- */

native32_shim_t g_shims[] = {
    { "_objApplyEffect@28",         shim_objApplyEffect },
    { "CreateWindowExA",            shim_CreateWindowExA },
    { "MoveWindow",                 shim_MoveWindow },
    { "GetPrivateProfileStringA",   shim_GetPrivateProfileStringA },
    { "GetPrivateProfileIntA",      shim_GetPrivateProfileIntA },
    { "WritePrivateProfileStringA", shim_WritePrivateProfileStringA },
    { "_objSetDestination@8",       shim_objSetDestination },
    { "_objSetVisibility@8",        shim_objSetVisibility },
    { "_objSetDrawOrder@8",         shim_objSetDrawOrder },
    { "_hbmpSetTransparencyColor@8", shim_hbmpSetTransparency },
    { "_srfDraw@4",                 shim_srfDraw },
    { "HeapAlloc",                  shim_HeapAlloc },
    { "HeapReAlloc",                shim_HeapReAlloc },
    { "HeapSize",                   shim_HeapSize },
    { "GlobalAlloc",                shim_GlobalAlloc },
    { "ExitProcess",                shim_ExitProcess },
    { "TerminateProcess",           shim_TerminateProcess },
    { "PostQuitMessage",            shim_PostQuitMessage },
    { "MessageBoxA",                shim_MessageBoxA },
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
    g_frame_ms = (double)GetPrivateProfileIntA("nedrecomp", "FrameMs", 40, path);
    trace_init(g_gamedir);
    char display[16];
    GetPrivateProfileStringA("nedrecomp", "Display", "gdi", display, sizeof display, path);
    g_gdi_display = _stricmp(display, "ddraw") != 0;
    g_scale = (int)GetPrivateProfileIntA("nedrecomp", "Scale", 2, path);
    if (g_scale < 1) g_scale = 1;
    if (g_scale > 8) g_scale = 8;
    g_resizable = GetPrivateProfileIntA("nedrecomp", "Resizable", 1, path) != 0;
    g_want_interp = GetPrivateProfileIntA("nedrecomp", "Interpolate", 0, path) != 0;
    g_pad = GetPrivateProfileIntA("nedrecomp", "PadBuffers", 1, path) != 0;
    pad_init();
    g_skip_blits = GetPrivateProfileIntA("nedrecomp", "SkipBadBlits", 1, path) != 0;
    g_want_serial = g_want_interp &&
                    GetPrivateProfileIntA("nedrecomp", "InterpSerialize", 1, path) != 0;
    rdx_serial_init(g_want_serial);
    if (!g_gdi_display) g_scale = 1, g_resizable = 0;   /* scaling lives in the GDI presenter */
    rdx_registry_init();
    timeBeginPeriod(1);    /* Sleep(1) means 1 ms, not the default 15.6 */
    fixes_log("[fix] frame pacing: %s\n", g_frame_ms > 0 ? "on" : "off");
    if (g_frame_ms > 0) fixes_log("[fix] at most one frame per %.0f ms\n", g_frame_ms);
}
