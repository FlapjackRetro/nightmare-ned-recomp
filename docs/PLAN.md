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

| # | Fix | Where |
|---|---|---|
| 1 | Read `ned.ini` from the exe's folder, not `%WINDIR%` | `0x430AF0` (or shim `GetWindowsDirectoryA` for that call) |
| 2 | Lock the shared mmio handle in the loader worker | `0x4588A0` and its loaders |
| 3 | Retry a failed load, then fail visibly instead of crashing | `0x459170` callers; `0x41D680` |
| 4 | Null-guard `objSetDestination` and friends | import shims on `dmix.dll` |
| 5 | Sleep in the load wait instead of spinning | `0x459170` |
| 6 | Frame pacing | main loop in `WinMain` (`0x44620F`...`0x446340`) |
| 7 | No 8-bit desktop needed | shim `IDirectDraw::GetDisplayMode` for RDX, or convert in our own present |

native32 runs lifted code under one machine lock and releases it around every
native call, so lifted threads do not run in parallel. The mmio calls are
native, though, so #2 is still needed.

## Phase 2: lift the Intel RDX DLLs

`dmix.dll`, `Dino2d.dll`, `rdxmmx.dll` (MMX, which `lift32_cpu` handles),
`rdxp5.dll`. This removes the DirectDraw and 8-bit dependency for good:
present the 8-bit surface through our own 32-bit blit.

## Phase 3 (optional): `win32hle`

Linux, no Wine. Needs DirectInput (not covered by `win32hle` today), a
Smacker decoder (ffmpeg has one), and DirectDraw up to the interface RDX uses.
