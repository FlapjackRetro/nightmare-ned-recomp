# Nightmare Ned recomp

Making Disney's **Nightmare Ned** (Disney Interactive, 1997) run properly on
Windows 11, by statically recompiling the game with
[pcrecomp](https://github.com/sp00nznet/pcrecomp).

**Bring your own disc.** No game files, and no code lifted from them, are in
this repository.

## Status

- **Playable on Windows 11** as `nedrecomp.exe`: `NITENED.EXE` statically
  recompiled with pcrecomp, hosted by native32. Stable speed, no crashes so
  far, no cnc-ddraw, no 8-bit display mode, no registry import, no admin.
  A 2x window by default, resizable.
- **Install:** `tools/ned_install.py` builds the game folder straight from
  the disc. The disc's 16-bit InstallShield 3 setup cannot run on 64-bit
  Windows.
- **Smooth motion** (opt-in, `Interpolate=1`): in-between frames at the
  display's refresh rate. See [docs/PLAN.md](docs/PLAN.md).

## Layout

| Path | What |
|---|---|
| `tools/is3extract.py` | InstallShield 3 `.Z` extractor (PKWARE DCL implode) |
| `tools/ned_install.py` | disc -> game folder, `ned.ini`, `rdx_effects.reg` |
| `tools/run_lift.py` | lift `NITENED.EXE` with pcrecomp into `src/recomp/gen` (git-ignored), then add back-edge yields and apply overrides |
| `src/main.c` | the native32 host (`nedrecomp.exe`) |
| `src/fixes.c`, `src/overrides.txt` | import shims and function overrides |
| `CMakeLists.txt` | MSVC x86 build |
| `docs/ANALYSIS.md` | how the retail exe starts, renders and loads, and why it fails on Windows 11 |
| `docs/RETAIL.md` | interim recipe for the retail exe |
| `docs/PLAN.md` | the recompilation plan and the fix list |
| `patches/` | NASM sources of the diagnostic patches used during analysis |

## Quick start

1. Build `nedrecomp.exe` (needs a pcrecomp checkout beside this repo and
   Visual Studio 2022 with C++), from a Developer PowerShell:

   ```
   python tools\run_lift.py ..\pcrecomp D:\path\to\NITENED.EXE
   cmake -S . -B build -G "Visual Studio 17 2022" -A Win32
   cmake --build build --config Release
   ```

   `run_lift.py` needs a `NITENED.EXE` to lift; step 2 makes one, so on a
   first build run step 2, then step 1 against `GAME\NITENED.EXE`, then
   step 2 again.

2. Build the game folder from your disc (D: here):

   ```
   python tools\ned_install.py D:\ C:\Games\NightmareNed
   ```

3. Run `C:\Games\NightmareNed\nedrecomp.exe`.

Settings are in the `[nedrecomp]` section of the game folder's `ned.ini`:

| Key | Default | |
|---|---|---|
| `Scale` | 2 | window size as a multiple of 640x480 |
| `Resizable` | 1 | resizable / maximizable window, 4:3 with black bars |
| `FrameMs` | 40 | shortest time between frames (25 fps); 0 = off |
| `Interpolate` | 0 | 1 = smooth scrolling and movement at the display's refresh rate; the game logic, animation cels and timing are unchanged (shown one game frame late) |
| `Display` | gdi | `ddraw` = the original DirectDraw path (then needs cnc-ddraw) |

[docs/RETAIL.md](docs/RETAIL.md) has the older recipe for running the
unmodified retail exe instead.

## Credits

Nightmare Ned is (c) 1997 Disney Interactive. The Intel RDX runtime is
(c) Intel; Smacker is (c) RAD Game Tools. See [NOTICE](NOTICE).
