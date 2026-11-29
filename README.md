# Nightmare Ned recomp

Making Disney's **Nightmare Ned** (Disney Interactive, 1997) run properly on
Windows 11, by statically recompiling the game with
[pcrecomp](https://github.com/sp00nznet/pcrecomp).

**Bring your own disc.** No game files, and no code lifted from them, are in
this repository.

## Status

- **Playable on Windows 11** as `nedrecomp.exe`: `NITENED.EXE` statically
  recompiled with pcrecomp, hosted by native32. Stable speed, level loads
  fixed, no cnc-ddraw, no 8-bit display mode, no registry import, no admin.
  A 2x window by default, resizable.
- **Install:** `tools/ned_install.py` builds the game folder straight from
  the disc. The disc's 16-bit InstallShield 3 setup cannot run on 64-bit
  Windows.
- **Smooth motion** (opt-in, `Interpolate=1`): in-between frames at the
  display's refresh rate; tested through the hospital hallway and into the
  next level. See [docs/PLAN.md](docs/PLAN.md).

Linux: the Windows build has been observed to launch under Wine 11.23 (WoW64)
and render its intro — see [docs/PROTON.md](docs/PROTON.md) for the result and
what is still unverified. A native build does not exist;
[docs/LINUX-PORT.md](docs/LINUX-PORT.md) is the port plan and its cost.

## Layout

| Path | What |
|---|---|
| `tools/is3extract.py` | InstallShield 3 `.Z` extractor (PKWARE DCL implode) |
| `tools/ned_install.py` | disc -> game folder, `ned.ini`, `rdx_effects.reg` |
| `tools/ned_repath.py` | rewrite a copied game folder's `ned.ini` paths for its new location |
| `tools/run_lift.py` | lift `NITENED.EXE` with pcrecomp into `src/recomp/gen` (git-ignored), then add back-edge yields and apply overrides |
| `src/main.c` | the native32 host (`nedrecomp.exe`) |
| `src/fixes.c`, `src/overrides.txt` | import shims and function overrides |
| `src/interp.c` | opt-in motion interpolation |
| `src/rdx_serial.c`, `src/rdx_imports.inc` | RDX calls one at a time while interpolating |
| `src/trace.c` | F9 frame trace (`nedtrace.log`) |
| `CMakeLists.txt` | MSVC x86 build |
| `docs/ANALYSIS.md` | how the retail exe starts, renders and loads, and why it fails on Windows 11 |
| `docs/RETAIL.md` | interim recipe for the retail exe |
| `docs/PLAN.md` | the recompilation plan and the fix list |
| `docs/PROTON.md` | running the Windows build under Proton: what to copy, what to capture |
| `docs/LINUX-PORT.md` | native Linux port plan: the `win32hle` host, the RDX DLLs, the cost |
| `patches/` | NASM sources of the diagnostic patches used during analysis |

## Build

`nedrecomp.exe` is `NITENED.EXE` statically recompiled to C by pcrecomp and
run on the native32 host. The lifted C is a derivative of the game, so it is
not in this repository: a build starts by making it from your own disc. From
nothing to a running build is the five steps below, a couple of minutes on a
desktop once the tools are installed, most of it waiting on the disc copy.

### What you need

| Thing | Notes |
|---|---|
| Windows 10 or 11, 64-bit | Windows only today: native32 forwards the game's imports to the real Win32 API |
| Visual Studio 2022 with the "Desktop development with C++" workload | MSVC v143 **x86** and a Windows 10/11 SDK. The IDE is not needed; Build Tools will do |
| CMake 3.20 or newer | VS 2022 ships one. Use a Developer PowerShell so `cmake`, `cl` and `msbuild` are on `PATH`: Start menu, "Developer PowerShell for VS 2022"; for Build Tools, `...\BuildTools\Common7\Tools\Launch-VsDevShell.ps1` |
| Python 3.10 or newer, plus `capstone` | pcrecomp's disassembler: `pip install capstone`. `pefile` is optional, pcrecomp has its own PE reader |
| a pcrecomp checkout | next to this repository, as `pcrecomp` (step 1) |
| the Nightmare Ned disc | CD or ISO. Nothing is downloaded |

### 1. Put pcrecomp beside this repository

```
git clone https://github.com/sp00nznet/pcrecomp ..\pcrecomp
pip install capstone
```

The build looks for `../pcrecomp` by default; step 4 says how to point it
somewhere else.

### 2. Build the game folder from your disc

`tools/ned_install.py` reads the disc itself, because the disc's 16-bit
InstallShield 3 setup cannot start on 64-bit Windows. Give it the disc's drive
letter, or a folder holding the disc's files, but **not** an `.iso` path. To
use an ISO, mount it first (double-click it in Explorer) and pass the new
drive letter, or extract it to a folder with 7-Zip and pass that folder.

```
python tools\ned_install.py D:\ C:\Games\NightmareNed
```

That writes `NITENED.EXE`, the RDX DLLs, `ned.ini`, `rdx_effects.reg` and the
`Data\`, `Sound\`, `Video\` and `Save\` folders. On a first build it ends with
"nedrecomp.exe not found", which is expected: there is nothing to copy in yet.

### 3. Lift the game

```
python tools\run_lift.py ..\pcrecomp C:\Games\NightmareNed\NITENED.EXE
```

This runs pcrecomp's translator over `NITENED.EXE` (about 3,000 functions) into
`src/recomp/gen`, then post-processes that C: back-edge yields, without which
the first level load deadlocks, and the function overrides listed in
`src/overrides.txt`. It takes a few seconds and ends with a line like

```
[postlift] 2800 back-edge yields added, 2 override(s) applied
```

`src/recomp/gen` is git-ignored. After editing `src/overrides.txt`, re-run only
the post-processing, no lifting:

```
python tools\run_lift.py --post-only
```

### 4. Build

From a Developer PowerShell in the repository root:

```
cmake -S . -B build -G "Visual Studio 17 2022" -A Win32
cmake --build build --config Release
```

- `-A Win32` is required: native32's bridge is inline x86 asm, and CMakeLists
  refuses a 64-bit build rather than failing later.
- pcrecomp comes from `../pcrecomp`. If yours is elsewhere, pass an absolute
  path, `-DPCRECOMP_DIR=C:\src\pcrecomp`. A relative path is resolved from the
  build directory, so on the line above `-DPCRECOMP_DIR=..\pcrecomp` would mean
  `build\..\pcrecomp`, not the repository's sibling.
- The result is `build\Release\nedrecomp.exe`, a 32-bit Windows program.

### 5. Run it

```
copy build\Release\nedrecomp.exe C:\Games\NightmareNed\
C:\Games\NightmareNed\nedrecomp.exe
```

Or rebuild the game folder with the exe in place, one command:

```
python tools\ned_install.py D:\ C:\Games\NightmareNed --exe build\Release\nedrecomp.exe
```

Run it from the game folder: it reads `ned.ini` from beside itself, and needs
no admin rights (the RDX effect keys go to `HKCU`, not `HKLM`).

### If a step stops early

| Message | What it means |
|---|---|
| `pcrecomp not found at ...` | no checkout beside the repository, or a wrong `-DPCRECOMP_DIR` |
| `No lifted code in src/recomp/gen` | step 3 has not run |
| `src/recomp/gen has not been post-processed` | run `python tools\run_lift.py --post-only` |
| `Build with MSVC for 32-bit x86` | `-A Win32` is missing, or CMake found another compiler |
| `does not look like the Nightmare Ned disc` | the `.iso` path, or a folder without `data\DATA32.Z` |
| `ModuleNotFoundError: No module named 'capstone'` | `pip install capstone` with the same Python that runs the tools |
| `python: can't open file ...\run_lift.py` | run the commands from the repository root |

## Settings

Settings are in the `[nedrecomp]` section of the game folder's `ned.ini`:

| Key | Default | |
|---|---|---|
| `Scale` | 2 | window size as a multiple of 640x480 |
| `Resizable` | 1 | resizable / maximizable window, 4:3 with black bars |
| `FrameMs` | 40 | shortest time between frames (25 fps); 0 = off |
| `Interpolate` | 0 | 1 = smooth scrolling and movement at the display's refresh rate; the game logic, animation cels and timing are unchanged (shown one game frame late) |
| `Display` | gdi | `ddraw` = the original DirectDraw path (then needs cnc-ddraw) |
| `PadBuffers` | 1 | 4 KB of spare room after every buffer of 64 KB or more, so a blit that runs past the end of an image reads zeroes; 0 = off |
| `SkipBadBlits` | 1 | a blit that cannot read its image is skipped instead of crashing (logged); 0 = off |

### Logs and traces

`nedrecomp.log` in the game folder lists the fixes in use and, if something
goes wrong, `[crash]` (where, with registers and the last game function),
`[exit]` (who quit the game) and `[msg]` (any error box) lines. Press **F9**
in game to start and stop a frame trace in `nedtrace.log`: every position,
view, cel and visibility change, RDX call and interpolation decision, frame
by frame. The trace file is appended to; delete it for a fresh one. For
hangs, set the environment variable `NED_WATCHDOG=1`: the log then gets a
line every 2 s with the game function running.

[docs/RETAIL.md](docs/RETAIL.md) has the older recipe for running the
unmodified retail exe instead.

## Credits

Nightmare Ned is (c) 1997 Disney Interactive. The Intel RDX runtime is
(c) Intel; Smacker is (c) RAD Game Tools. See [NOTICE](NOTICE).
