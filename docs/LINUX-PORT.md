# Native Linux port plan

What it would take to run Nightmare Ned on Linux with no Wine: the lifted C
compiled by `gcc -m32` and hosted by pcrecomp's `win32hle`, the runtime that
answers Win32 itself on libc/POSIX/SDL2. This is the long path; running the
existing Windows build under Proton is the short one
([PROTON.md](PROTON.md)). The numbers below were measured from the retail
files, not estimated.

## Why the current build cannot be retargeted

`native32` is the Windows host, and it is MSVC x86 only: its bridge is inline
asm, the lifted code runs with the guest's SEH chain on the real `fs:[0]`, and
[CMakeLists.txt](../CMakeLists.txt) refuses any compiler but MSVC for 32-bit.
`win32hle` is the portable counterpart: same shim ABI, no inline asm, no OS
exception handler, a window through SDL2.

Its one hard limit is the blocker here: **it runs lifted C, not machine code.**
`LoadLibraryA` of a real DLL maps it and prints `(its code is not run)`
(`runtime/win32hle/module.c`). So every DLL the game calls into has to be
lifted, or answered by a shim.

## The surface, measured

The game's own imports, read from the built game folder (`pcrecomp`'s
`tools/pe/extract_imports.py`):

| Module | Functions | What it is |
|---|---|---|
| `KERNEL32` | 94 | process, heap, files, threads, profile (`ned.ini`) |
| `USER32` | 31 | window, message loop, paint, rectangles |
| `WINMM` | 11 | `mmio*` (10) for RIFF/WAV reading, `joyGetPosEx`, `timeGetTime` |
| `GDI32` | 1 | `GetSystemPaletteEntries` |
| `DINPUT` | 1 | `DirectInputCreateA` |
| `DSOUND` | 1 | `DirectSoundCreate` |
| `dmix` | 26 | Intel RDX: mix, groups, objects, surfaces, sprites |
| `Dino2d` | 27 | Intel RDX: backgrounds, sequences, tiles, palette effects, `FX_*` |
| `smackw32` | 8 | Smacker video |

The DLLs behind those imports, disassembled with `pcrecomp`'s `disasm32`:

| DLL | Functions | Instructions | Notes |
|---|---|---|---|
| `dmix.dll` | 723 | 67,212 | the RDX core: surfaces, mix, groups |
| `Dino2d.dll` | 507 | 32,510 | RDX 2D objects and effects, calls dmix |
| `rdxp5.dll` | 2,116 | 528,866 | the Pentium surface blitter |
| `rdxmmx.dll` | 2,176 | 552,132 | the same blitter for MMX |
| `SMACKW32.DLL` | 664 | 90,757 | Smacker decoder |

That is **6,186 functions**, twice the game's 3,021, and most of the
instructions are in the two blitters.

## What `win32hle` already answers

Checked in the layer, against this game's imports: `DirectInputCreateA` (DI 3
and 5), `DirectSoundCreate`, `mmioOpenA`/`mmioRead`/`mmioDescend`/... (RIFF),
`timeGetTime`, `joyGetPosEx`, `GetSystemPaletteEntries`, `CreatePalette`/
`SelectPalette`/`RealizePalette`, `StretchDIBits`, `GetDeviceCaps`,
`GetPrivateProfile*`/`WritePrivateProfileStringA`, the in-memory registry,
windows and the message pump, and a software DirectDraw 1/2/4 (surfaces,
palettes, blits) behind an SDL2 window.

Gaps this game would hit: `SetDIBitsToDevice` (the Windows build's GDI
presentation uses it; `StretchDIBits` is there, so the shim is small), Smacker
(only Bink on ffmpeg exists), `waveOut` is a silent device (fine if the audio
goes through DirectSound), and **no guest SEH**: `RaiseException` ends the run.

## The plan

### P0 — spike: can the lifter take the RDX code? (1 day)

Lift `dmix.dll` alone with `tools/lift/lift32.py` as a library, the way other
pcrecomp projects lift renderer DLLs, and see what fails. Exit criterion: it
produces C that compiles, and `lift/difftest.py --pe dmix.dll` passes on a
sample. If it does not, the rest of this plan changes shape.

### P1 — host skeleton (2–4 days)

A second CMake target that links `win32hle` + `recomp32` instead of
`native32`, boots the already-lifted `NITENED.EXE` (`recomp_host_init`/
`_boot`/`_run`), and binds permissively so every unanswered import prints its
own name when called. 32-bit flat build (`gcc -m32`, `RECOMP_FLAT_MEMORY`,
non-PIE so `0x400000` stays free for the game image) or a based 64-bit build
with `RECOMP_MEM_BASE`. Exit criterion: `WinMain` runs and creates its window.

### P2 — the surface: two routes, and the cheap one first

**(a) Lift the blitters.** 4,292 functions and over a million instructions of
1997 MMX. Weeks of work, and the least interesting code in the project.

**(b) Replace the blitter instead.** Nothing in the game imports `rdxp5.dll`
or `rdxmmx.dll`: `dmix.dll` loads one of them at runtime by name — both names
are strings inside it — and calls its 56 exports. They are the pixel
primitives, not a general API: `Blit8to16`, `Blit8to32`, `ClipSprite8`,
`FillBkg`, `CKeyBlit`, `ASMDrawFullTiles`, `ASMGridShear`, `CompressSprite16`,
and so on. Answering those 56 in C against the layer's framebuffer replaces
4,292 lifted functions with 56 shims, doing the same pixel work `gdi32.c`
already does. The lift still keeps `dmix` and `Dino2d` (1,230 functions), but
those are ordinary 1997 C, not hand-written MMX.

Recommendation: start at (b). Keep (a) for the day a shim proves wrong.

**(c) Smacker, the same way.** The game imports 8 of `SMACKW32.DLL`'s 664
functions: `SmackOpen`, `SmackClose`, `SmackDoFrame`, `SmackNextFrame`,
`SmackGoto`, `SmackToBuffer`, `SmackWait`, `SmackSoundUseDirectSound`. The layer
already answers Bink on ffmpeg (`bink.c`), and ffmpeg decodes Smacker, so an
8-call shim removes that lift as well.

With (b) and (c) the lift is `dmix` and `Dino2d` alone: **1,230 functions** of
ordinary 1997 C, not 6,186 including the blitters.

### P3 — port the fixes

| Fix (see [PLAN.md](PLAN.md)) | On `win32hle` |
|---|---|
| `ned.ini` from the game folder | may not be needed: the layer's profile calls are host paths, not `%WINDIR%` |
| registry to `HKCU` | keep the redirect, or seed the in-memory registry with the nine RDX effect keys at startup |
| hide `DDRAW`/`DCIMAN32` from `dmix` | not needed if route (b) answers the surface calls; the layer's software DirectDraw is a fallback |
| GDI presentation and scaling | `SetDIBitsToDevice` shim; scaling moves to `screen.c`'s SDL2 presenter |
| pad buffers after large allocations | re-check on the layer's heap; the guard may still be wanted |
| skip a faulting blit (vectored handler) | drop it: no SEH in the layer, so a bad blit aborts — the padding fix matters more |
| smooth motion / RDX serialisation | `rdx_serial.c` serialises against native32's machine lock; on the layer the equivalent is `hle_block_begin`/`_end`, so the locking has to be rethought, not copied |

### P4 — bring-up (1–2 weeks, unknown until P1–P3 exist)

Intro video, main menu, the hospital hallway, level loads, keyboard, audio.
Each is a run with the permissive bind's "unanswered import" lines as the work
list.

### P5 — packaging

One binary plus SDL2, a launcher file under `.recomp.json`, or a Steam
shortcut. Proton stays the supported path until this runs a full level.

## Effort, honestly

Route (b) is a few weeks of part-time work with the risk concentrated in P0/P1.
Route (a) is months. Neither is a prerequisite for answering issue #1: the
Proton triage decides whether a native port is even wanted.

## Risks

- **1997 MMX/x87 under `lift32`** — unknown until P0; the blitters are the
  least standard code in the corpus.
- **No guest SEH** — if RDX raises or unwinds through SEH, the layer stops the
  run; this is the one gap that could invalidate route (b).
- **Audio path** — the game creates DirectSound itself, but `dmix`/`Dino2d`
  also use `WINMM` and mmio; which one carries music is unverified.
- **Palettes** — 8-bit surfaces on a 32-bit SDL2 window; the layer has the DIB
  machinery, but this game's palette use is unusual (it drives RDX's effect
  modules through it).

## On the fresh Ubuntu machine, first

```bash
sudo dpkg --add-architecture i386
sudo apt install gcc-multilib libsdl2-dev:i386 libsdl2-ttf-dev:i386 \
                 pkg-config python3-pip
git clone https://github.com/FlapjackRetro/nightmare-ned-recomp
git clone https://github.com/sp00nznet/pcrecomp
pip install capstone
```

Then prove the layer itself works on that box before touching the game:

```bash
pcrecomp/runtime/win32hle/build_selftests.sh
```

Every selftest printing `ok` means the SDL2, input, GDI, DirectDraw and
DirectSound answers are healthy there, and a failure is the layer's, not the
port's. The game's own lift is portable and reproducible on Linux
(`python tools/run_lift.py ../pcrecomp <game folder>/NITENED.EXE`, seconds);
only the host build is Windows-only today.
