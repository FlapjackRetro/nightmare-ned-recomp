# Running the Windows build under Proton

`nedrecomp.exe` is a 32-bit Windows program, so Proton can run it; nothing
here builds for Linux. This is the triage path for
[issue #1](https://github.com/FlapjackRetro/nightmare-ned-recomp/issues/1):
carry the Windows build to a Linux machine, watch where Proton stops, and
decide from that whether the host needs a Wine fix or the project needs a
native port ([LINUX-PORT.md](LINUX-PORT.md)).

## Result (verified, 2026-11)

The Windows build carried across and **launches under Wine**. On Ubuntu 26.04
with Wine 11.23 `amd64-wow64` (Kron4ek's build, run with its `bin/wine`
directly — no Steam, no i386 packages) `nedrecomp.exe` reaches its main
window ("NightMare Ned (C) Disney Interactive 1997", 1280x960 at `Scale=2`),
renders and animates the intro/title screen, and stays up with no `[crash]`,
`[exit]` or `[msg]` line over ~90 s. The fixed-address re-launch worked
(`[bind] 0x00400000: 169 native, 0 guest, 31 shimmed, 0 unresolved`).

**The opposite direction matters more: Proton's traditional 32-bit Wine
fails.** Proton GE 11-15 (Wine 11.0 Staging, the traditional 32-bit build, run
with its `files/bin/wine`) reproduces the issue's instant exit:
`[loader] 0x00400000+0x12C000 is already in use (allocation at 00330000)`, then
`cannot map ...NITENED.EXE at 0x00400000`. The cause is the fixed base:
`NITENED.EXE` must map at `0x00400000`, and traditional 32-bit Wine reserves
three 1 MB thread stacks at `0x00130000`, `0x00230000` and `0x00330000` during
process start; the last one spans `0x00330000–0x0042ffff` and covers the game's
base. WoW64 Wine keeps that range free — that is why the WoW64 build works and
Proton does not. Setting `NATIVE32_HELD=1` does not help; the range is gone
either way.

Two things that look alarming in the log and are not:

- **A `C0000005` fetch fault at `0x00446420`, repeatedly.** That is the game's
  window procedure (`WndProc`), registered in `sub_445f70`. native32 maps the
  guest's code non-executable on purpose, so every `DispatchMessageA` →
  `WndProc` faults and the vectored handler redirects to the lifted code. One
  fault per dispatched message is the normal Windows→guest callback path, on
  Windows too (`NATIVE32_DEBUG_CHILD=1` names the same `sub_00446420`).
- **`ICALL: unresolved VA 0x00467B10 from 0x0048F170`.** An indirect call to a
  guest address that is not a lifted function entry; the lift prints it and
  returns 0. Present on Windows as well.

Still open before this can be called Proton-compatible: a real play-through
(keyboard/mouse, Smacker intro video, a level load into the hospital hallway,
audio) — none of which a headless triage box can exercise — and the address
collision below. See [#1](https://github.com/FlapjackRetro/nightmare-ned-recomp/issues/1).

## The Proton fix

`0x00400000` is not taken by a DLL: it is taken by Wine itself. A
`WINEDEBUG=+virtual` trace of the process start shows the three 1 MB
thread-stack reservations above being made before the first builtin `.so` is
mapped and before `main`. They are not the host's imports, so there is nothing
the host can `VirtualAlloc` first to win the race. That rules out the obvious
native32 fix (import only `kernel32`, then `LoadLibrary` the rest): it would
still meet three already-reserved stacks.

The working routes are:

1. **Run under a WoW64 Wine** — the path proven to work end to end here; Wine
   10/11 `amd64-wow64` keeps the 32-bit address space laid out so `0x00400000`
   stays free.
2. **Move the stacks in Wine.** Wine's preloader/loader places those stacks; a
   Wine change, or a custom preloader that reserves `0x00400000` before
   `wine_init`, would free the base for every low-based recomp game. That is
   Wine work, not this repository's.
3. **The native Linux port** ([LINUX-PORT.md](LINUX-PORT.md)) sidesteps Wine
   entirely, at the cost documented there.

`NATIVE32_HELD=1` does not help: the range is gone before the host's first
instruction runs.

The one dependency change this triage motivated: the host now links the
VC/UCRT statically ([CMakeLists.txt](../CMakeLists.txt)), so a prefix without
`VCRUNTIME140.dll` no longer fails before `main`.

## What to carry over

The build is not committed (`build/` and `src/recomp/gen` are git-ignored), so
copy it across; the Linux workspace has nothing to rebuild it with.

| What | Where it comes from | Size |
|---|---|---|
| `nedrecomp.exe` | `build\Release\nedrecomp.exe` after the README's Build steps | 10.8 MB |
| the game folder | `python tools\ned_install.py D:\ C:\Games\NightmareNed --exe build\Release\nedrecomp.exe` | ~430 MB |

Build the game folder **on Windows**, then copy the whole directory. `ned.ini`
holds absolute Windows paths ([tools/ned_install.py](../tools/ned_install.py)),
so a folder made by Linux's Python would point at `/home/...` and the game
would find no data. The disc image is not needed on the Linux side.

The exe opens everything beside itself: `NITENED.EXE`, `ned.ini`, the Intel RDX
DLLs (`dmix.dll`, `Dino2d.dll`, `dinoav.dll`, `rdxam.dll`, `rdxmmx.dll`,
`rdxp5.dll`), `SMACKW32.DLL`, and `Data\`, `Sound\`, `Video\`, `Save\`. It also
sets its working directory there ([src/main.c](../src/main.c)). Keep
`nedrecomp.exe` in that folder; do not launch it from the desktop.

### Point `ned.ini` at the folder's new home

`ned.ini` holds absolute paths from the machine that wrote it, so a copied
folder still names the old directory and the game finds no data. Rewrite the
eight `[Ned Directories]` values for where the folder now is:

```
python3 tools/ned_repath.py /home/you/NightmareNed
```

That writes `FullAppPath=Z:\home\you\NightmareNed\` and the seven others, using
Wine's default `Z:` drive, which maps to `/`. If the folder lives inside the
prefix, pass its Windows path instead and it is kept as written:

```
python3 tools/ned_repath.py 'C:\Games\NightmareNed'
```

## Launching

Inside Steam, as in the issue: **Add a Non-Steam Game** → `nedrecomp.exe`, then
set its launch options:

```
PROTON_LOG=1 %command%
```

Environment variables go in the same line, before `%command%`. Outside Steam,
run it with the Proton build of Wine, from the game folder:

```
# Proton's own wine, version as installed
~/.steam/steam/steamapps/common/"Proton 9.0"/dist/bin/wine nedrecomp.exe
```

Two files are written: `nedrecomp.log` in the game folder (the host's own log)
and `~/steam-<appid>.log` (Proton's, with `PROTON_LOG=1`; `PROTON_LOG_DIR` moves
it). The host also prints to stderr, which Steam keeps in the Proton log.

## Where the host leans on Windows

| Mechanism | Where | Why it is the suspect |
|---|---|---|
| re-launches itself: `CreateProcessA` suspended, `VirtualAllocEx` reserves `0x400000`+`NITENED.EXE` in the child, parent waits | [native32.c:409-500](https://github.com/sp00nznet/pcrecomp/blob/main/runtime/native32/native32.c#L409-L500) | a fixed-address reservation across process creation is where Wine's loader and Windows' differ most |
| job object with `KILL_ON_JOB_CLOSE`, child assigned | native32.c, same function | the host ignores a failure here, so it only matters if the child never starts |
| optional debug loop (`NATIVE32_DEBUG_CHILD=1`): `DebugActiveProcess`, `WaitForDebugEvent` | native32.c | only active when asked |
| inline-asm SEH/TEB games: `fs:[0]`, `fs:[0x14]` pushed and restored around calls | native32.c | the lifted code's exception and unwind paths depend on a real TEB layout |
| host linked at `0x60000000` with `/DYNAMICBASE:NO`; the game must own `0x400000` | [CMakeLists.txt](../CMakeLists.txt) | the game image must be free at its retail base |
| dynamic VC/UCRT links (`VCRUNTIME140.dll`, `api-ms-win-crt-*`) | the exe's import table | was: a prefix without the VC runtime fails before `main`; now linked static, see below |
| real Intel RDX DLLs and `SMACKW32.DLL` execute MMX/x87 code | the game folder | Wine must run 1997 MMX DLLs; it usually does |
| presents through `SetDIBitsToDevice` with the game's 8-bit palette | [src/fixes.c](../src/fixes.c) | unremarkable on Wine; a blank or wrongly coloured window starts here |

## Experiments, in order

1. **Baseline.** Launch as above, capture both logs, note the exit code. An
   instant silent exit with no window is the expected failure to explain.
2. **Skip the re-launch.** Set `NATIVE32_HELD=1` in the launch options. The
   host then maps the game at `0x400000` in its own process
   ([native32.c:412](https://github.com/sp00nznet/pcrecomp/blob/main/runtime/native32/native32.c#L412-L415)).
   If the game launches with it and not without, the re-launch is the blocker,
   and that is worth fixing in the host for everyone.
3. **Name the exception.** Add `NATIVE32_DEBUG_CHILD=1`; the debug loop prints
   `[debug] exception <code> at <addr> (first/second chance) in sub_<VA>`, which
   names the lifted function a crash lands in.
4. **Missing runtime.** (Now static-linked after a rebuild: skip.) With an old
   `nedrecomp.exe`, if the Proton log says `Library VCRUNTIME140.dll not found`
   (or an `api-ms-win-crt-*`), install it into the prefix:
   `protontricks <appid> vcrun2022`.
5. **Watchdog.** `NED_WATCHDOG=1` logs the lifted function every 2 s; for a
   window that appears and hangs rather than exits.

## Reading the logs

| Line | Meaning | Next |
|---|---|---|
| `[native32] cannot start the host again (error N)` | the self re-launch failed | try `NATIVE32_HELD=1`; report N |
| `[native32] 0x... is taken at process start` | the fixed reservation failed | `NATIVE32_HELD=1`, then a host change |
| `[module] LoadLibraryA("..."): not found` | a game DLL did not load | check the file is beside the exe, and its arch |
| `[bind] ... unresolved` | an import the host could not resolve | paste the block |
| `err:module:import_dll Library ... not found` | Wine-level missing DLL | `protontricks ... vcrun2022` |
| `wine: Unhandled page fault` / `EXCEPTION_ACCESS_VIOLATION` | a crash inside lifted or real code | with `NATIVE32_DEBUG_CHILD=1`, the `[debug]` line names the function |
| `[crash]`, `[exit]`, `[msg]` in `nedrecomp.log` | the host's own report: where it died, who quit, any dialog text | paste those lines |
| nothing at all in `nedrecomp.log` | died before `fixes_init` | check the working directory and the VC runtime |

## What to send back

For a useful report: distro and kernel, Proton version, GPU and driver, whether
Steam or direct `wine`, the full `nedrecomp.log`, the first 100 lines and every
`err:`/`fixme:` line around the launch in the Proton log, the exit code, and the
result of experiment 2 (`NATIVE32_HELD=1`).

## If it runs

A window at 640x480 scaled 2x, the Disney intro, then the main menu, is a
working launch. Check next: keyboard and mouse, the intro video (Smacker), a
level load into the hospital hallway, and audio — then the same host can be
called Proton-compatible, with the remaining gaps listed rather than fixed
speculatively.
