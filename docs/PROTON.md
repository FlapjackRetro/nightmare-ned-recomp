# Running the Windows build under Proton

`nedrecomp.exe` is a 32-bit Windows program, so Proton can run it; nothing
here builds for Linux. This is the triage path for
[issue #1](https://github.com/FlapjackRetro/nightmare-ned-recomp/issues/1):
carry the Windows build to a Linux machine, watch where Proton stops, and
decide from that whether the host needs a Wine fix or the project needs a
native port ([LINUX-PORT.md](LINUX-PORT.md)).

## Verified launch results

**GE-Proton11-15, Ubuntu 24.04.5 (2026-12-01).** Running GE's Wine directly
in WoW64 mode, the host reserved and committed the retail image at
`0x00400000`. The Disney Interactive intro animated in the 1280×960 client
area at `Scale=2`, confirmed by capturing different frames two seconds apart.
For that configuration see [Launching](#launching). If the window opens solid
blue, see [Solid blue window](#solid-blue-window).

In the same GE release and prefix, the traditional 32-bit launch exited with
code 2. The trace showed three 1 MiB reservations starting at `0x00130000`,
`0x00230000` and `0x00330000`. The last spans `0x00330000–0x0042FFFF`,
overlapping the base of `NITENED.EXE`. Both the normal launch and the run with
`NATIVE32_HELD=1` reported `0x00400000+0x12C000 is already in use (allocation
at 00330000)`.

**Standalone Wine, Ubuntu 26.04 (2026-11).** Kron4ek's Wine 11.23
`amd64-wow64` also launched the game directly. It rendered the intro/title
screen and stayed up for about 90 seconds. The host reported
`[bind] 0x00400000: 169 native, 0 guest, 31 shimmed, 0 unresolved`.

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

Keyboard and mouse input, audio, and loading a level into the hospital hallway
still need a play-through. [Issue #1](https://github.com/FlapjackRetro/nightmare-ned-recomp/issues/1)

## Why traditional 32-bit Wine exits

Wine reserves the overlapping stack space before the host reaches `main`.
Delaying DLL imports or skipping the host's re-launch leaves that reservation
in place. GE's WoW64 mode keeps the range free. Changing stack placement in
Wine is another possible approach for traditional 32-bit mode. The
[native Linux port plan](LINUX-PORT.md) describes the separate work needed to
run without Wine.

The one dependency change this triage motivated: the host now links the
VC/UCRT statically ([CMakeLists.txt](../CMakeLists.txt)), so a prefix without
`VCRUNTIME140.dll` no longer fails before `main`.

## What to carry over

The build is not committed (`build/` and `src/recomp/gen` are git-ignored), so
provide a built Windows executable and the game files from your own disc.

| What | Where it comes from | Size |
|---|---|---|
| `nedrecomp.exe` | `build\Release\nedrecomp.exe` after the README's Build steps | 10.8 MB |
| the game folder | `python tools\ned_install.py D:\ C:\Games\NightmareNed --exe build\Release\nedrecomp.exe` | ~430 MB |

You can copy an installed game directory from Windows or run
`tools/ned_install.py` against an extracted disc on Linux. In either case,
[rewrite the paths in `ned.ini`](#point-nedini-at-the-folders-new-home)
for the final game location.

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

### Direct launch with GE-Proton11-15 (verified)

On the test machine, run `~/repos/nightmare-ned-game/play.sh` from any
terminal. This local launcher uses the game and runtime directories below.
For another installation, adjust the paths to your game, extracted
[GE-Proton11-15 x86_64 release](https://github.com/GloriousEggroll/proton-ge-custom/releases/tag/GE-Proton11-15),
and dedicated Wine prefix. Keep the runtime and prefix in a persistent
directory so the same command works after a reboot.

```bash
game="$HOME/repos/nightmare-ned-game"
runtime_dir="$HOME/repos/nightmare-ned-runtime"
ge="$runtime_dir/GE-Proton11-15-x86_64/files"

export WINEARCH=wow64
export WINEPREFIX="$runtime_dir/prefix"
export WINEDLLPATH="$ge/lib/vkd3d:$ge/lib/wine"
export LD_LIBRARY_PATH="$ge/lib/x86_64-linux-gnu:$ge/lib/i386-linux-gnu${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export WINEDLLOVERRIDES=winemenubuilder.exe=d

cd "$game" && "$ge/bin/wine" ./nedrecomp.exe
```

Wine initializes the prefix on first use. The host writes `nedrecomp.log`
beside the executable. Look for the animated Disney Interactive logo to
confirm that the game is drawing frames.

### Steam launch option

Add `nedrecomp.exe` as a non-Steam game. Under **Properties → Compatibility**,
select **GE-Proton11-15**. Under **General → Launch Options**, enter:

```text
PROTON_USE_WOW64=1 PROTON_LOG=1 %command%
```

GE's launcher translates `PROTON_USE_WOW64=1` to `WINEARCH=wow64` on x86_64.
The verified run above used GE's Wine directly. The Steam launch path still
needs a test. With logging enabled, Steam writes `~/steam-<appid>.log`.

### Solid blue window

If the window opens but stays solid blue, check the window metrics in the
**prefix used to launch the game**. In the reproduced case, the game kept
opening movies and drawing frames. Wine reported a client area zero pixels
tall because the title-bar height had become 5,434,094 pixels.

Close the game. For a direct launch, use the environment variables from the
direct-launch example in the same terminal. For Steam, point `WINEPREFIX` at
the shortcut's actual `steamapps/compatdata/<appid>/pfx` and `ge` at the
selected GE installation's `files` directory. Inspect these three string values:

```bash
key='HKCU\Control Panel\Desktop\WindowMetrics'
for name in CaptionHeight MenuHeight SmCaptionHeight; do
    "$ge/bin/wine" reg query "$key" /v "$name"
done
```

| Value | Observed in the blue-window prefix | GE-Proton11-15 default |
|---|---:|---:|
| `CaptionHeight` | 5434094 | 25 |
| `MenuHeight` | 10867998 | 18 |
| `SmCaptionHeight` | 5434094 | 17 |

If you find those oversized values, restore the defaults from GE's
`files/share/default_pfx/user.reg` in that prefix:

```bash
"$ge/bin/wine" reg add "$key" /v CaptionHeight   /t REG_SZ /d 25 /f
"$ge/bin/wine" reg add "$key" /v MenuHeight      /t REG_SZ /d 18 /f
"$ge/bin/wine" reg add "$key" /v SmCaptionHeight /t REG_SZ /d 17 /f
"$ge/bin/wineserver" -w
```

The last command waits for programs using that prefix to exit. Relaunch the
game with WoW64 enabled. Restoring these values brought back the animated
intro with the original executable and the same `Scale=2` setting.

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

1. **Baseline.** To reproduce the traditional 32-bit failure with GE's Wine
   directly, use the direct-launch environment above and run
   `env -u WINEARCH "$ge/bin/wine" ./nedrecomp.exe` from the game folder.
   Record the exit code and compare the log with the WoW64 run.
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
| `[native32] 0x... is taken at process start` | the fixed reservation failed | enable [GE-Proton WoW64 mode](#launching) |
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

Watch for motion in the Disney intro and continue to the main menu. Then test
keyboard and mouse, audio, and a level load into the hospital hallway.
