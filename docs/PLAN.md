# Recompilation plan

Built with [pcrecomp](https://github.com/sp00nznet/pcrecomp).

## Phase 1: `NITENED.EXE` on `native32` (Windows, 32-bit)

Lift only the game exe. Keep `dmix.dll`, `Dino2d.dll`, `SMACKW32.DLL` and the
system DLLs real; `native32` forwards imports to them.

1. Recon: `python -m tools.pe.pe_analyze game\NITENED.EXE`
2. Lift: `python -m tools game\NITENED.EXE --all` into `src/recomp/gen/`
   (git-ignored: lifted output is a derivative of the game binary).
3. Score: `tools/disasm/score_recovery.py` against an IDA or Ghidra export.
   The binary has no symbols, so treat it as a second opinion.
4. Host: `src/main.c`, following `runtime/native32/native32.h`:
   `native32_init` -> `native32_hold_image` -> `native32_map` ->
   `native32_bind` (with our shims) -> `native32_call_guest(entry)`.
5. Build: `cmake -B build -A Win32`, then `cmake --build build`.

Fixes, as hand-written overrides of lifted functions or import shims:

| # | Fix | Where | Status |
|---|---|---|---|
| 1 | Read `ned.ini` from the game folder, not `%WINDIR%` | shims on the three `*PrivateProfile*` imports | in `src/fixes.c` |
| 2 | Lock the shared mmio handle in the loader worker | `0x4588A0` and its loaders | waiting on the load-failure log |
| 3 | Retry a failed load, then fail visibly instead of crashing | `0x459170` callers; `0x41D680` | failures logged; no retry yet |
| 4 | Null-guard `objSetDestination` and friends | import shims on `dmix.dll` / `Dino2d.dll` | in `src/fixes.c` |
| 5 | Wait for a load without spinning | override of `0x459170` | in `src/fixes.c` |
| 6 | Frame pacing: at most one frame per 40 ms (25 fps; the scripted sequences keep their own 83 ms) | shim on `dmix!srfDraw` | in `src/fixes.c`; `FrameMs` in `[nedrecomp]` of `ned.ini` |
| 7 | No 8-bit desktop, no DirectDraw, no cnc-ddraw | hooks in `dmix.dll`'s imports: hide `DDRAW.DLL`/`DCIMAN32.DLL`, `GetDeviceCaps(BITSPIXEL)` = 8, `SetDIBitsToDevice` gets the game's palette (`0x4C3740`); shim `objApplyEffect` accepts `FX_DDRAW_RENDER_CALLBACK` | in `src/fixes.c`; `Display=ddraw` in `[nedrecomp]` goes back to DirectDraw |
| 9 | Bigger, resizable window | shims on the game's `CreateWindowExA` / `MoveWindow`; RDX's `GetClientRect` / `MoveWindow` see 640x480; `SetDIBitsToDevice` hook stretches (nearest neighbour, 4:3, black bars) | in `src/fixes.c`; `Scale`, `Resizable` |
| 10 | Smooth motion, opt-in | `src/interp.c`: record each frame's `objAdjView` / `objAdjPosition` / `objSetPosition` steps; the `srfDraw` hook draws in-between frames (objects nudged back by the unshown part of their step, then restored and checked) until the game's frame is due. Snaps: first position, shown or hidden since the last drawn frame (compared frame to frame: the game re-sets some objects' visibility every frame), steps over 96 px. On an animation-cel change only the steady travel of the frame before glides and the cel's offset snaps (surgeons riding the hallway scroll). Deleted objects are forgotten. No in-betweens for 3 frames after a create / delete / image load, and those frames are drawn the vanilla way (at once) | in `src/interp.c`; `Interpolate=1` |
| 11 | Interpolation draws extra frames and draws the game's frame late, so RDX must not be busy elsewhere meanwhile | `src/rdx_serial.c`: a pass-through shim for every RDX import, generated from the import table (`src/rdx_imports.inc`); one RDX lock around each call, around each in-between frame, and from the game's `srfDraw` until its delayed frame is out; never waited for while holding the machine lock | in `src/rdx_serial.c`; only with `Interpolate=1` |
| 12 | Safety net: room after large buffers, so a blit that runs a little past the end of its source reads zeroes instead of faulting | allocations of 64 KB or more, by the game (`HeapAlloc`, `HeapReAlloc`, `GlobalAlloc`) and by the RDX DLLs (import tables patched), get 4 KB of zeroed room after them; `HeapSize` reports the size asked for | in `src/fixes.c`; `PadBuffers=0` turns it off |
| 13 | Safety net: a fault inside RDXP5's row blitter skips that one blit | a first-in-line vectored handler: an access violation inside `RDXP5.DLL+0x7C10..0x7F7B` resumes at the function's shared exit (+0x7F7B: seven pops, `ret`); entry and exit bytes are checked before it is armed; every skip is logged | in `src/fixes.c`; `SkipBadBlits=0` turns it off |
| 14 | (Recomp bug, now fixed) the delete hooks looked `sprDelete` / `bkgDelete` up in dmix.dll, but Dino2d.dll exports them, so they never ran: the next level drew the old backgrounds from freed memory (streaks, then RDXP5 crashes on level loads) | each delete hook looks its function up in its own DLL and logs if it is missing | in `src/trace.c` |
| 8 | No registry import, no admin | hook `RegOpenKeyExA` in `dmix.dll`: `HKLM\SOFTWARE\Intel\RDX` -> `HKCU\Software\NightmareNedRecomp\Intel\RDX`, written at startup | in `src/fixes.c` |

### Threads under native32

native32 runs lifted code under one machine lock and hands it over only at
native calls. Two consequences:

- The lifted threads never run in parallel. The mmio race (#2) can still
  happen at native call boundaries, but should be much rarer than on the
  retail exe. The first build logs every failed load to find out.
- The default hand-over interval (`RECOMP_YIELD_EVERY` = 0x10000 back-edges)
  starved the loader and sound threads: a long black screen after the intro
  and skipping audio. 0x1000 (`NED_YIELD_EVERY` in CMake) removed both.
- A lifted spin-wait makes no native call, so it never lets the thread it
  waits for run. `0x459170` is exactly that: the first level load would
  deadlock. Hence #5, and the `RECOMP_BACKEDGE()` yields that
  `tools/run_lift.py` adds before every backward branch (pcrecomp's
  `generate.py` does the same; its translator path does not).

### Building

The README's [Build](../README.md#build) section has the prerequisites and the
first-build order (game folder, then lift, then CMake). Once a game folder
exists, from the repository root with pcrecomp checked out at `..\pcrecomp`:

```
python tools\run_lift.py ..\pcrecomp C:\Games\NightmareNed\NITENED.EXE
cmake -S . -B build -G "Visual Studio 17 2022" -A Win32
cmake --build build --config Release
```

Copy `build\Release\nedrecomp.exe` into the game folder and run it there.
It writes `nedrecomp.log` beside itself.

## Phase 2: lift the Intel RDX DLLs

`dmix.dll`, `Dino2d.dll`, `rdxmmx.dll` (MMX, which `lift32_cpu` handles),
`rdxp5.dll`. This removes the DirectDraw and 8-bit dependency for good:
present the 8-bit surface through our own 32-bit blit.

## Phase 3 (optional): `win32hle`

Linux, no Wine. Needs DirectInput (not covered by `win32hle` today), a
Smacker decoder (ffmpeg has one), and DirectDraw up to the interface RDX uses.
